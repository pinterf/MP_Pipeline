#include "common.h"
#define NETSERVER_SIMPLE_MACRO_NAME
#define NETSERVER_IMPLEMENTATION
#include "NetServer.h"
#include "SharedMemoryCommon.h" // get_transfer_planes
#include "slave_common.h"

#include <assert.h>
#include <exception>
#include <memory>
#include <system_error>

using namespace std;

AVSValue __cdecl Create_NetServer(AVSValue args, void* user_data, IScriptEnvironment* env)
{
    NetServer_parameter_storage_t params(args);
    AVSValue aux_clips = ARG(aux_clips);
    if (!aux_clips.Defined())
    {
        aux_clips = AVSValue(NULL, 0); // zero sized intentionally
    }
    const int array_size = aux_clips.ArraySize();
    if (array_size > MAX_EXPORTED_CLIPS)
    {
        env->ThrowError("MPP_NetServer: Each process can only export no more than %d clips.", MAX_EXPORTED_CLIPS);
    }
    unique_ptr<PClip[]> clips(new PClip[array_size + 2]);
    clips[0] = ARG(child).AsClip();
    for (int i = 0; i < array_size; i++)
    {
        clips[i + 1] = aux_clips[i].AsClip();
    }
    clips[array_size + 1] = NULL;
    const bool audio = ARG(audio).AsBool(true);
    unique_ptr<VideoInfo[]> vi_array(new VideoInfo[array_size + 1]);
    for (int i = 0; i < array_size + 1; i++)
    {
        vi_array[i] = clips[i]->GetVideoInfo();
        if (!audio)
        {
            // "### audio: off": the downstream clips have no audio
            vi_array[i].audio_samples_per_second = 0;
            vi_array[i].num_audio_samples = 0;
        }
    }
    try
    {
        return new NetServer(clips.get(), array_size + 1, vi_array.get(), params, env);
    } catch (AvisynthError&) {
        throw;
    } catch (std::exception& e) {
        env->ThrowError("MPP_NetServer: %s", e.what());
    } catch (...) {
        env->ThrowError("MPP_NetServer: Unknown exception");
    }
    return AVSValue();
}

NetServer::NetServer(const PClip clips[], int clip_count, const VideoInfo vi_array[], const NetServer_parameter_storage_t& o, IScriptEnvironment* env) :
    NetServer_parameter_storage_t(o),
    GenericVideoFilter(clips[0]),
    _env(env),
    _fetcher(clips, _max_cache_frames, _cache_behind, env),
    _vi(vi_array, vi_array + clip_count),
    _props_caps(detect_frame_props_caps(env)),
    _shutdown(false)
{
    if (!_props)
    {
        // "### frame props: off": the frames go downstream without properties
        _props_caps.has_props = false;
    }
    if (!platform::socket_handover_available())
    {
        env->ThrowError("MPP_NetServer: it runs in an MP_Pipeline slave process only.");
    }
    try
    {
        _accept_thread = std::thread([this] { accept_proc(); });
    } catch (const std::system_error&) {
        env->ThrowError("MPP_NetServer: Unable to create thread.");
    }
}

NetServer::~NetServer()
{
    _shutdown = true;
    _fetcher.signal_shutdown();
    if (_accept_thread.joinable())
    {
        _accept_thread.join();
    }
    std::vector<std::thread> threads;
    {
        std::lock_guard<std::mutex> guard(_connections_lock);
        for (auto& s : _sockets)
        {
            s->shutdown(); // ends the connection threads' receive
        }
        threads.swap(_connection_threads);
    }
    for (auto& t : threads)
    {
        if (t.joinable())
        {
            t.join();
        }
    }
    _sockets.clear();
}

void NetServer::accept_proc()
{
    while (!_shutdown)
    {
        bool ended = false;
        std::unique_ptr<platform::Socket> socket = platform::take_handed_over_socket(200, ended);
        if (ended)
        {
            return; // the master closed our input: no more connections come
        }
        if (!socket)
        {
            continue;
        }
        socket->set_stream_options();
        std::lock_guard<std::mutex> guard(_connections_lock);
        if (_shutdown)
        {
            break;
        }
        platform::Socket* s = socket.get();
        _sockets.push_back(std::move(socket));
        try
        {
            _connection_threads.push_back(std::thread([this, s] { connection_proc(s); }));
        } catch (const std::system_error&) {
            s->shutdown();
        }
    }
}

void NetServer::connection_proc(platform::Socket* socket)
{
    std::string error;
    {
        NetWriter hello;
        hello.u16(NET_PROTOCOL_VERSION);
        hello.u32((uint32_t)_vi.size());
        for (const VideoInfo& vi : _vi)
        {
            net_write_video_info(hello, vi);
        }
        if (!net_send(*socket, NET_SERVER_HELLO, 0, hello, error))
        {
            return;
        }
    }
    NetMessage request;
    std::vector<uint8_t> buffer;
    while (!_shutdown)
    {
        if (!net_receive(*socket, request, error))
        {
            return; // the client is gone (or the server shuts down)
        }
        if (!handle_request(*socket, request, buffer))
        {
            return;
        }
    }
}

bool NetServer::send_frame(platform::Socket& socket, uint32_t request_id, int clip_index, int n, std::vector<uint8_t>& buffer)
{
    PVideoFrame frame;
    {
        std::lock_guard<std::mutex> guard(_fetcher_lock);
        frame = _fetcher.GetFrame(clip_index, n, _env);
    }
    if (!frame)
    {
        return net_send_error(socket, request_id, "Unable to fetch frame");
    }
    const VideoInfo& vi = _vi[clip_index];
    int planes[4];
    const int plane_count = get_transfer_planes(vi, planes);
    const size_t props_size = serialize_frame_props(_env, _props_caps, frame, nullptr, 0);

    NetWriter meta;
    meta.u32((uint32_t)clip_index);
    meta.i32(n);
    meta.u8(0); // no compression
    meta.u8((uint8_t)plane_count);
    size_t data_size = 0;
    for (int p = 0; p < plane_count; p++)
    {
        const int row_size = vi.RowSize(planes[p]);
        const int height = vi.height >> vi.GetPlaneHeightSubsampling(planes[p]);
        meta.u32((uint32_t)row_size);
        meta.u32((uint32_t)height);
        data_size += (size_t)row_size * (size_t)height;
    }
    meta.u32((uint32_t)props_size);

    buffer.resize(data_size + props_size);
    uint8_t* dst = buffer.data();
    for (int p = 0; p < plane_count; p++)
    {
        const int row_size = vi.RowSize(planes[p]);
        const int height = vi.height >> vi.GetPlaneHeightSubsampling(planes[p]);
        const uint8_t* src = frame->GetReadPtr(planes[p]);
        const int pitch = frame->GetPitch(planes[p]);
        for (int y = 0; y < height; y++)
        {
            memcpy(dst, src, (size_t)row_size);
            dst += row_size;
            src += pitch;
        }
    }
    if (props_size > 0)
    {
        serialize_frame_props(_env, _props_caps, frame, dst, props_size);
    }
    std::string error;
    return net_send(socket, NET_FRAME, request_id, meta.buffer.data(), meta.buffer.size(), buffer.data(), buffer.size(), error);
}

bool NetServer::handle_request(platform::Socket& socket, const NetMessage& request, std::vector<uint8_t>& buffer)
{
    try
    {
        NetReader r(request.payload.data(), request.payload.size());
        switch (request.type)
        {
        case NET_GET_FRAME:
        {
            const uint32_t clip_index = r.u32();
            const int32_t n = r.i32();
            if (clip_index >= _vi.size())
            {
                return net_send_error(socket, request.request_id, "Invalid clip index.");
            }
            return send_frame(socket, request.request_id, (int)clip_index, n, buffer);
        }
        case NET_GET_PARITY:
        {
            const uint32_t clip_index = r.u32();
            const int32_t n = r.i32();
            if (clip_index >= _vi.size())
            {
                return net_send_error(socket, request.request_id, "Invalid clip index.");
            }
            bool parity;
            {
                std::lock_guard<std::mutex> guard(_fetcher_lock);
                parity = _fetcher.GetParity((int)clip_index, n);
            }
            NetWriter w;
            w.u8(parity ? 1 : 0);
            std::string error;
            return net_send(socket, NET_PARITY, request.request_id, w, error);
        }
        case NET_GET_AUDIO:
        {
            const uint32_t clip_index = r.u32();
            const int64_t start = r.i64();
            const int64_t count = r.i64();
            if (clip_index >= _vi.size() || !_vi[clip_index].HasAudio() || count <= 0 ||
                _vi[clip_index].BytesFromAudioSamples(count) > (int64_t)NET_AUDIO_CHUNK_BYTES * 16)
            {
                return net_send_error(socket, request.request_id, "Invalid audio request.");
            }
            buffer.resize((size_t)_vi[clip_index].BytesFromAudioSamples(count));
            {
                std::lock_guard<std::mutex> guard(_fetcher_lock);
                _fetcher.GetAudio((int)clip_index, buffer.data(), start, count, _env);
            }
            std::string error;
            return net_send(socket, NET_AUDIO, request.request_id, buffer.data(), buffer.size(), NULL, 0, error);
        }
        default:
            net_send_error(socket, request.request_id, "Unknown request.");
            return false;
        }
    } catch (const AvisynthError& e) {
        return net_send_error(socket, request.request_id, e.msg);
    } catch (const std::exception& e) {
        return net_send_error(socket, request.request_id, e.what());
    }
}

PVideoFrame NetServer::GetFrame(int n, IScriptEnvironment* env)
{
    std::lock_guard<std::mutex> guard(_fetcher_lock);
    return _fetcher.GetFrame(0, n, env);
}

bool NetServer::GetParity(int n)
{
    std::lock_guard<std::mutex> guard(_fetcher_lock);
    return _fetcher.GetParity(0, n);
}
