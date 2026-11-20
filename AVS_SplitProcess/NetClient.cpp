#include "common.h"
#define NETCLIENT_SIMPLE_MACRO_NAME
#define NETCLIENT_IMPLEMENTATION
#include "NetClient.h"
#include "SafeEnv.h"
#include "SharedMemoryCommon.h" // get_transfer_planes, is_v13_pixel_type
#include "TwoSidedLock.h"       // PeerLostError

#include <algorithm>
#include <map>
#include <stdexcept>

using namespace std;

AVSValue __cdecl Create_NetClient(AVSValue args, void* user_data, IScriptEnvironment* env)
{
    try
    {
        return new NetClient(NetClient_parameter_storage_t(args), env);
    } catch (AvisynthError&) {
        throw;
    } catch (std::exception& e) {
        env->ThrowError("MPP_NetClient: %s", e.what());
    } catch (...) {
        env->ThrowError("MPP_NetClient: Unknown exception");
    }
    return AVSValue();
}

// reads the NET_SERVER_HELLO in message into the connection; false: error tells why
static bool read_server_hello(const NetMessage& message, NetClientConnection& connection, std::string& error)
{
    try
    {
        NetReader r(message.payload.data(), message.payload.size());
        const uint16_t version = r.u16();
        if (version != NET_PROTOCOL_VERSION)
        {
            error = "the server has protocol version " + std::to_string(version) + ", this client " +
                std::to_string(NET_PROTOCOL_VERSION) + " (use the same MP_Pipeline version).";
            return false;
        }
        const uint32_t clip_count = r.u32();
        connection.clips.clear();
        for (uint32_t i = 0; i < clip_count; i++)
        {
            connection.clips.push_back(net_read_video_info(r));
        }
    } catch (const std::runtime_error& e) {
        error = e.what();
        return false;
    }
    return true;
}

NetClient::NetClient(const NetClient_parameter_storage_t& o, IScriptEnvironment* env) :
    NetClient_parameter_storage_t(o),
    _props_caps(detect_frame_props_caps(env))
{
    memset(&_vi, 0, sizeof(_vi));
    _connection = strcmp(_session, NET_REVERSE_SESSION_ID) == 0 ? take_reverse_connection(env) : connect(env);
    if (_clip_index < 0 || (size_t)_clip_index >= _connection->clips.size())
    {
        env->ThrowError("MPP_NetClient: the server has %u clips, clip_index %d is invalid.", (unsigned)_connection->clips.size(), _clip_index);
    }
    _vi = _connection->clips[_clip_index];
    if (is_v13_pixel_type(_vi.pixel_type))
    {
        bool supported = true;
        try
        {
            env->CheckVersion(13);
        } catch (const AvisynthError&) {
            supported = false;
        }
        if (!supported)
        {
            env->ThrowError("MPP_NetClient: the upstream clip format (YA, 4:4:0, or 4:1:1 / 4:1:0 with alpha or more than 8 bits) "
                "needs AviSynth+ interface V13 or later in this process.");
        }
    }
}

std::shared_ptr<NetClientConnection> NetClient::connect(IScriptEnvironment* env)
{
    std::shared_ptr<NetClientConnection> connection = std::make_shared<NetClientConnection>();
    std::string error;
    connection->socket = platform::Socket::connect(_host, _agent_port, 10000, error);
    if (!connection->socket)
    {
        env->ThrowError("MPP_NetClient: %s", error.c_str());
    }
    connection->socket->set_stream_options();

    // the agent checks the request and hands the connection over to the block's server, which
    // answers with NET_SERVER_HELLO
    if (!net_open_data_connection(*connection->socket, _session, _token, (uint32_t)_port, connection->reply, error) ||
        !read_server_hello(connection->reply, *connection, error))
    {
        env->ThrowError("MPP_NetClient: connection to %s:%d (block server %d): %s", _host, _agent_port, _port, error.c_str());
    }
    return connection;
}

std::shared_ptr<NetClientConnection> NetClient::take_reverse_connection(IScriptEnvironment* env)
{
    // one connection per upstream server in the process: the master opens one for each slave
    // of a block on this machine that may read the server's clips
    static std::mutex lock;
    static std::map<int, std::shared_ptr<NetClientConnection> > connections;
    std::lock_guard<std::mutex> guard(lock);
    auto it = connections.find(_port);
    if (it != connections.end())
    {
        return it->second;
    }
    bool ended = false;
    std::unique_ptr<platform::Socket> socket = platform::take_handed_over_socket(NET_CONNECT_TIMEOUT_MS, ended, (uint32_t)_port);
    if (!socket)
    {
        env->ThrowError("MPP_NetClient: the connection to block server %d on the master's machine did not arrive (%s).", _port,
            ended ? "the slave's input ended" : "timeout");
    }
    socket->set_stream_options();
    std::shared_ptr<NetClientConnection> connection = std::make_shared<NetClientConnection>();
    connection->socket = std::move(socket);
    std::string error;
    // the server speaks first
    bool ok = net_receive_timeout(*connection->socket, connection->reply, NET_CONNECT_TIMEOUT_MS, error);
    if (ok && connection->reply.type != NET_SERVER_HELLO)
    {
        error = "unexpected answer";
        ok = false;
    }
    if (!ok || !read_server_hello(connection->reply, *connection, error))
    {
        env->ThrowError("MPP_NetClient: connection to block server %d on the master's machine: %s", _port, error.c_str());
    }
    connections[_port] = connection;
    return connection;
}

NetClient::~NetClient()
{
}

bool NetClient::exchange(uint16_t type, const NetWriter& request, NetMessage& reply, std::string& error)
{
    platform::Socket& socket = *_connection->socket;
    const uint32_t id = ++_connection->next_request_id;
    if (!net_send(socket, type, id, request, error) || !net_receive(socket, reply, error))
    {
        return false;
    }
    if (reply.request_id != id)
    {
        error = "unexpected answer from the server";
        return false;
    }
    return true;
}

void NetClient::throw_lost(IScriptEnvironment* env)
{
    env->ThrowError("MPP_NetClient: %s (%s)", PeerLostError().what(), _connection->lost_error.c_str());
}

void NetClient::throw_reply_error(const NetMessage& reply, IScriptEnvironment* env)
{
    std::string text = "unexpected answer";
    if (reply.type == NET_ERROR)
    {
        try
        {
            NetReader r(reply.payload.data(), reply.payload.size());
            text = r.string();
        } catch (const std::runtime_error&) {
        }
    }
    env->ThrowError("MPP_NetClient: Server got error: %s", text.c_str());
}

PVideoFrame NetClient::GetFrame(int n, IScriptEnvironment* env)
{
    NetClientConnection& c = *_connection;
    std::lock_guard<std::mutex> guard(c.lock);
    if (c.lost)
    {
        throw_lost(env);
    }
    NetWriter w;
    w.u32((uint32_t)_clip_index);
    w.i32(n);
    std::string error;
    if (!exchange(NET_GET_FRAME, w, c.reply, error))
    {
        c.lost_error = error;
        c.lost = true;
        throw_lost(env);
    }
    if (c.reply.type != NET_FRAME)
    {
        throw_reply_error(c.reply, env);
    }

    PVideoFrame frame = SafeNewVideoFrame(env, _vi);
    std::string props_error;
    try
    {
        NetReader r(c.reply.payload.data(), c.reply.payload.size());
        r.u32(); // clip index
        r.i32(); // frame number
        if (r.u8() != 0)
        {
            throw std::runtime_error("compressed frames are not supported");
        }
        int planes[4];
        const int plane_count = get_transfer_planes(_vi, planes);
        if (r.u8() != plane_count)
        {
            throw std::runtime_error("the frame layout of the server differs");
        }
        int row_sizes[4], heights[4];
        size_t data_size = 0;
        for (int p = 0; p < plane_count; p++)
        {
            row_sizes[p] = (int)r.u32();
            heights[p] = (int)r.u32();
            if (row_sizes[p] != _vi.RowSize(planes[p]) || heights[p] != (_vi.height >> _vi.GetPlaneHeightSubsampling(planes[p])))
            {
                throw std::runtime_error("the frame layout of the server differs");
            }
            data_size += (size_t)row_sizes[p] * (size_t)heights[p];
        }
        const uint32_t props_size = r.u32();
        if (r.left() != data_size + props_size)
        {
            throw std::runtime_error("Malformed network message.");
        }
        const uint8_t* src = r.current();
        for (int p = 0; p < plane_count; p++)
        {
            uint8_t* dst = frame->GetWritePtr(planes[p]);
            const int pitch = frame->GetPitch(planes[p]);
            for (int y = 0; y < heights[p]; y++)
            {
                memcpy(dst, src, (size_t)row_sizes[p]);
                dst += pitch;
                src += row_sizes[p];
            }
        }
        if (props_size > 0)
        {
            try
            {
                deserialize_frame_props(env, _props_caps, frame, src, props_size);
            } catch (const std::exception& e) {
                props_error = e.what();
            } catch (const AvisynthError& e) {
                props_error = e.msg;
            }
        }
    } catch (const std::runtime_error& e) {
        env->ThrowError("MPP_NetClient: %s", e.what());
    }
    if (!props_error.empty())
    {
        env->ThrowError("MPP_NetClient: frame properties: %s", props_error.c_str());
    }
    return frame;
}

bool NetClient::GetParity(int n)
{
    NetClientConnection& c = *_connection;
    std::lock_guard<std::mutex> guard(c.lock);
    if (c.lost)
    {
        return false;
    }
    NetWriter w;
    w.u32((uint32_t)_clip_index);
    w.i32(n);
    std::string error;
    if (!exchange(NET_GET_PARITY, w, c.reply, error))
    {
        c.lost_error = error;
        c.lost = true;
        return false;
    }
    return c.reply.type == NET_PARITY && c.reply.payload.size() == 1 && c.reply.payload[0] != 0;
}

void NetClient::GetAudio(void* buf, int64_t start, int64_t count, IScriptEnvironment* env)
{
    if (count <= 0 || !_vi.HasAudio())
    {
        return;
    }
    NetClientConnection& c = *_connection;
    std::lock_guard<std::mutex> guard(c.lock);
    if (c.lost)
    {
        throw_lost(env);
    }
    const int64_t chunk_samples = std::max<int64_t>(1, NET_AUDIO_CHUNK_BYTES / std::max(1, _vi.BytesPerAudioSample()));
    uint8_t* dst = (uint8_t*)buf;
    for (int64_t done = 0; done < count; )
    {
        const int64_t n = std::min(chunk_samples, count - done);
        NetWriter w;
        w.u32((uint32_t)_clip_index);
        w.i64(start + done);
        w.i64(n);
        std::string error;
        if (!exchange(NET_GET_AUDIO, w, c.reply, error))
        {
            c.lost_error = error;
            c.lost = true;
            throw_lost(env);
        }
        if (c.reply.type != NET_AUDIO)
        {
            throw_reply_error(c.reply, env);
        }
        const size_t bytes = (size_t)_vi.BytesFromAudioSamples(n);
        if (c.reply.payload.size() != bytes)
        {
            env->ThrowError("MPP_NetClient: Malformed network message.");
        }
        memcpy(dst + _vi.BytesFromAudioSamples(done), c.reply.payload.data(), bytes);
        done += n;
    }
}

int NetClient::SetCacheHints(int cachehints, int frame_range)
{
    return 0;
}

const VideoInfo& NetClient::GetVideoInfo()
{
    return _vi;
}
