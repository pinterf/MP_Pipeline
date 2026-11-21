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

// the number of requests with the same step that lock the read-ahead on that step (or move the
// lock to another step), as PATTERN_LOCK_LENGTH in the AviSynth+ Prefetcher
static const int NET_PATTERN_LOCK_LENGTH = 3;
// payload buffers kept for reuse per connection
static const size_t NET_SPARE_BUFFERS = 4;

// MPP_NET_READ_AHEAD, or the default
static int read_ahead_setting()
{
    static const int setting = []() {
        std::string value;
        if (!platform::get_environment_variable("MPP_NET_READ_AHEAD", value) || value.empty())
        {
            return NET_DEFAULT_READ_AHEAD;
        }
        return std::max(0, std::min(64, atoi(value.c_str())));
    }();
    return setting;
}

// the frames read ahead of a clip: the setting, fewer for large frames (the frames on the way and
// the ones arrived, up to twice as many, within NET_READ_AHEAD_MAX_BYTES)
static int read_ahead_frames(const VideoInfo& vi)
{
    if (!vi.HasVideo())
    {
        return 0;
    }
    int planes[4];
    const int plane_count = get_transfer_planes(vi, planes);
    size_t bytes = 0;
    for (int p = 0; p < plane_count; p++)
    {
        bytes += (size_t)vi.RowSize(planes[p]) * (size_t)(vi.height >> vi.GetPlaneHeightSubsampling(planes[p]));
    }
    const size_t limit = NET_READ_AHEAD_MAX_BYTES / (2 * std::max<size_t>(1, bytes));
    return (int)std::min<size_t>((size_t)read_ahead_setting(), limit);
}

static std::vector<uint8_t> take_buffer(NetClientConnection& c)
{
    std::vector<uint8_t> buffer;
    if (!c.spare_buffers.empty())
    {
        buffer = std::move(c.spare_buffers.back());
        c.spare_buffers.pop_back();
    }
    return buffer;
}

static void recycle_buffer(NetClientConnection& c, std::vector<uint8_t>&& buffer)
{
    if (buffer.capacity() > 0 && c.spare_buffers.size() < NET_SPARE_BUFFERS)
    {
        c.spare_buffers.push_back(std::move(buffer));
    }
}

// request id a was sent before b (the ids wrap around)
static bool sent_before(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) < 0;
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
    _read_ahead = read_ahead_frames(_vi);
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
    const uint32_t id = ++_connection->next_request_id;
    return net_send(*_connection->socket, type, id, request, error) && receive_until(id, reply, error);
}

bool NetClient::receive_until(uint32_t id, NetMessage& reply, std::string& error)
{
    NetClientConnection& c = *_connection;
    // the answers of the frames requested ahead before this request come first
    while (!c.pending.empty() && sent_before(c.pending.front().request_id, id))
    {
        const NetClientConnection::Pending p = c.pending.front();
        c.pending.pop_front();
        NetClientConnection::Arrived a;
        a.clip_index = p.clip_index;
        a.frame = p.frame;
        a.message.payload = take_buffer(c);
        if (!net_receive(*c.socket, a.message, error))
        {
            return false;
        }
        if (a.message.request_id != p.request_id)
        {
            error = "unexpected answer from the server";
            return false;
        }
        c.arrived.push_back(std::move(a));
        // the frames nobody asked for go (the oldest first)
        const size_t limit = 2 * (size_t)std::max(1, read_ahead_frames(c.clips[p.clip_index]));
        size_t count = 0;
        for (auto it = c.arrived.rbegin(); it != c.arrived.rend(); ++it)
        {
            count += it->clip_index == p.clip_index ? 1 : 0;
        }
        for (auto it = c.arrived.begin(); count > limit && it != c.arrived.end(); )
        {
            if (it->clip_index == p.clip_index)
            {
                recycle_buffer(c, std::move(it->message.payload));
                it = c.arrived.erase(it);
                count--;
            } else {
                ++it;
            }
        }
    }
    if (!net_receive(*c.socket, reply, error))
    {
        return false;
    }
    if (reply.request_id != id)
    {
        error = "unexpected answer from the server";
        return false;
    }
    if (!c.pending.empty() && c.pending.front().request_id == id)
    {
        c.pending.pop_front();
    }
    return true;
}

bool NetClient::send_frame_request(int n, uint32_t& id, std::string& error)
{
    NetWriter w;
    w.u32((uint32_t)_clip_index);
    w.i32(n);
    id = ++_connection->next_request_id;
    return net_send(*_connection->socket, NET_GET_FRAME, id, w, error);
}

bool NetClient::dense_window(int& step, int& farthest) const
{
    if (_recent_count < (unsigned)NET_DENSE_WINDOW)
    {
        return false;
    }
    const int* lo = std::min_element(_recent, _recent + NET_DENSE_WINDOW);
    const int* hi = std::max_element(_recent, _recent + NET_DENSE_WINDOW);
    if ((int64_t)*hi - *lo != NET_DENSE_WINDOW - 1)
    {
        return false;
    }
    bool seen[NET_DENSE_WINDOW] = {};
    for (int v : _recent)
    {
        if (seen[v - *lo])
        {
            return false;
        }
        seen[v - *lo] = true;
    }
    // the direction: from the oldest request to the newest
    const int oldest = _recent[_recent_count % NET_DENSE_WINDOW];
    const int newest = _recent[(_recent_count - 1) % NET_DENSE_WINDOW];
    step = newest > oldest ? 1 : -1;
    farthest = step > 0 ? *hi : *lo;
    return true;
}

void NetClient::update_pattern(int n, bool known)
{
    _recent[_recent_count % NET_DENSE_WINDOW] = n;
    _recent_count++;
    bool jump = false;
    if (_locked)
    {
        const int64_t along = ((int64_t)n - _farthest) * _locked_pattern; // > 0: beyond the farthest
        const int64_t reach = (int64_t)(_read_ahead + 1) * _locked_pattern * _locked_pattern;
        if (known || (along > 0 && along <= reach))
        {
            // the pattern holds (a frame read ahead, or one just beyond them), also when the
            // threads of the host ask for the frames slightly out of order
            _pattern_hits = 0;
            _pattern_misses = 0;
            if (along > 0)
            {
                _farthest = n;
                _last_requested = n;
            }
            _run++;
            return;
        }
        // a little behind the farthest frame (out of order, or a step back) is no jump, but it
        // counts for the pattern rules below
        jump = !(along <= 0 && -along <= reach);
    }
    // the AviSynth+ Prefetcher's rules
    const bool was_locked = _locked;
    const int was_pattern = _locked_pattern;
    int pattern = n - _last_requested;
    _last_requested = n;
    if (pattern == 0)
    {
        pattern = 1;
    }
    if (_locked)
    {
        if (_locked_pattern == pattern)
        {
            _pattern_hits = 0;   // tracks _pattern
            _pattern_misses = 0; // tracks _locked_pattern
        } else if (_pattern == pattern) {
            _pattern_hits++;
            _pattern_misses++;
        } else {
            _pattern_hits = 0;
            _pattern_misses++;
        }
        _pattern = pattern;
        if (_pattern_misses >= NET_PATTERN_LOCK_LENGTH && _pattern_hits >= NET_PATTERN_LOCK_LENGTH)
        {
            _locked_pattern = _pattern;
            _pattern_hits = 0;
            _pattern_misses = 0;
        } else if (_pattern_misses >= NET_PATTERN_LOCK_LENGTH && _pattern_hits < NET_PATTERN_LOCK_LENGTH) {
            _locked = false;
        }
    } else {
        if (_pattern == pattern)
        {
            _pattern_hits++;
            _pattern_misses = 0;
        } else {
            _pattern_hits = 0;
            _pattern_misses++;
        }
        _pattern = pattern;
        if (_pattern_hits >= NET_PATTERN_LOCK_LENGTH)
        {
            _locked_pattern = pattern;
            _pattern_misses = 0;
            _locked = true;
        }
    }

    if (!_locked)
    {
        _run = 0;
        int step, farthest;
        if (dense_window(step, farthest))
        {
            // consecutive frames out of order: forward or backward from the farthest one
            _locked = true;
            _locked_pattern = _pattern = step;
            _pattern_hits = _pattern_misses = 0;
            _farthest = farthest;
            _run = NET_DENSE_WINDOW;
        }
    } else if (!was_locked || _locked_pattern != was_pattern) {
        // a new pattern: the requests that locked it are the run so far
        _farthest = n;
        _run = NET_PATTERN_LOCK_LENGTH + 1;
    } else if (jump) {
        // the same pattern after a jump: the read-ahead starts small from here
        _farthest = n;
        _run = 0;
    }
}

bool NetClient::read_ahead(int n, std::string& error)
{
    if (_read_ahead <= 0 || !_locked)
    {
        return true; // nothing is read ahead without a pattern (it would delay the next request)
    }
    // the depth grows with the run of requests that fit the pattern
    const int depth = std::min(_read_ahead, (_run + 1) / 2);
    NetClientConnection& c = *_connection;
    int on_the_way = 0;
    for (const auto& p : c.pending)
    {
        on_the_way += p.clip_index == _clip_index ? 1 : 0;
    }
    for (int i = 1; i <= depth && on_the_way < depth; i++)
    {
        const int64_t f = (int64_t)n + (int64_t)_locked_pattern * i;
        if (f < 0 || f >= _vi.num_frames)
        {
            break;
        }
        const auto same = [&](int clip_index, int frame) { return clip_index == _clip_index && frame == (int)f; };
        const int delivered = (int)std::min<unsigned>(_delivered_count, NET_DELIVERED_HISTORY);
        if (std::find(_delivered, _delivered + delivered, (int)f) != _delivered + delivered ||std::any_of(c.pending.begin(), c.pending.end(), [&](const NetClientConnection::Pending& p) { return same(p.clip_index, p.frame); }) ||
            std::any_of(c.arrived.begin(), c.arrived.end(), [&](const NetClientConnection::Arrived& a) { return same(a.clip_index, a.frame); }))
        {
            continue;
        }
        uint32_t id;
        if (!send_frame_request((int)f, id, error))
        {
            return false;
        }
        c.pending.push_back(NetClientConnection::Pending{ id, _clip_index, (int)f });
        on_the_way++;
    }
    return true;
}

void NetClient::throw_on_lost(const std::string& error, IScriptEnvironment* env)
{
    _connection->lost_error = error;
    _connection->lost = true;
    throw_lost(env);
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
    NetMessage reply;
    {
        std::lock_guard<std::mutex> guard(c.lock);
        if (c.lost)
        {
            throw_lost(env);
        }
        auto arrived = std::find_if(c.arrived.begin(), c.arrived.end(),
            [&](const NetClientConnection::Arrived& a) { return a.clip_index == _clip_index && a.frame == n; });
        auto pending = c.pending.end();
        if (arrived == c.arrived.end())
        {
            pending = std::find_if(c.pending.begin(), c.pending.end(),
                [&](const NetClientConnection::Pending& p) { return p.clip_index == _clip_index && p.frame == n; });
        }
        update_pattern(n, arrived != c.arrived.end() || pending != c.pending.end());
        _delivered[_delivered_count % NET_DELIVERED_HISTORY] = n;
        _delivered_count++;
        std::string error;
        if (arrived != c.arrived.end())
        {
            reply = std::move(arrived->message);
            c.arrived.erase(arrived);
            if (!read_ahead(_farthest, error))
            {
                throw_on_lost(error, env);
            }
        } else {
            uint32_t id = 0;
            if (pending != c.pending.end())
            {
                id = pending->request_id;
            } else if (!send_frame_request(n, id, error)) {
                throw_on_lost(error, env);
            }
            // the next requests go out before this answer is read: the server works on them
            // while this frame is on its way and while the host works on it
            reply.payload = take_buffer(c);
            if (!read_ahead(_farthest, error) || !receive_until(id, reply, error))
            {
                throw_on_lost(error, env);
            }
        }
    }
    // the copy into the frame without the connection's lock (the threads of a host copy in parallel)
    PVideoFrame frame = decode_frame(reply, n, env);
    {
        std::lock_guard<std::mutex> guard(c.lock);
        recycle_buffer(c, std::move(reply.payload));
    }
    return frame;
}

PVideoFrame NetClient::decode_frame(const NetMessage& reply, int n, IScriptEnvironment* env)
{
    if (reply.type != NET_FRAME)
    {
        throw_reply_error(reply, env);
    }
    PVideoFrame frame = SafeNewVideoFrame(env, _vi);
    std::string props_error;
    try
    {
        NetReader r(reply.payload.data(), reply.payload.size());
        const uint32_t clip_index = r.u32();
        const int32_t frame_number = r.i32();
        if (clip_index != (uint32_t)_clip_index || frame_number != n)
        {
            throw std::runtime_error("unexpected answer from the server (another frame)");
        }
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
