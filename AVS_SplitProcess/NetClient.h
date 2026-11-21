#pragma once

// MPP_NetClient: a clip of an upstream block, read over TCP (the network transport, see
// NetProtocol.h). Normally it connects to the agent of the server's machine (the remote agent, or
// the master's local agent), which hands the connection over to the block's MPP_NetServer: one
// connection per client. With the session NET_REVERSE_SESSION_ID the server is on the master's
// machine and this client runs on an agent's machine: the master opened the connection (to the
// agent, which handed it over to this slave), and every client of that server in this process
// shares it. The requests of several threads take turns on a connection.
//
// Read-ahead: the server answers the requests of a connection in order, so the client can send
// the requests of the frames it expects next without waiting for the answers (the network's round
// trip is then hidden behind the work of the host). The access pattern is detected as the
// AviSynth+ Prefetcher does (the step between two requests has to repeat PATTERN_LOCK_LENGTH times
// to lock on: forward, backward, every 2nd frame...), with these differences, since a frame read
// ahead in vain delays the next real request on the connection:
// - nothing is read ahead while no pattern is locked;
// - the depth grows with the run of requests that fit the pattern (half of it, up to the
//   setting), and starts again after a jump or a new pattern;
// - a request of a frame already read ahead, or near the farthest one, keeps the lock, and six
//   requests covering six consecutive frames in any order lock too (the threads of a
//   multithreaded host ask for the frames out of order).
// MPP_NET_READ_AHEAD (environment variable of the client's process): the frames read ahead per
// clip at most, default NET_DEFAULT_READ_AHEAD, 0: off.

#include "NetClient.def.h"
#include "FrameProps.h"
#include "NetProtocol.h"
#include "avisynth.h"
#include "platform.h"

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// the session parameter of a client whose connection the master opens (see above)
#define NET_REVERSE_SESSION_ID "reverse"

static const int NET_DEFAULT_READ_AHEAD = 4;
// the frames read ahead by a client take at most this much memory (fewer frames of a large format)
static const size_t NET_READ_AHEAD_MAX_BYTES = 256u << 20;

// a connection to a server, used by one client or (reverse) by every client of the server in the
// process
struct NetClientConnection
{
    // a frame request sent ahead, its answer not received yet (in the order of sending)
    struct Pending
    {
        uint32_t request_id;
        int clip_index;
        int frame;
    };
    // the answer of a frame request sent ahead (NET_FRAME or NET_ERROR), not asked for yet
    struct Arrived
    {
        int clip_index;
        int frame;
        NetMessage message;
    };

    std::mutex lock;
    std::unique_ptr<platform::Socket> socket;
    uint32_t next_request_id = 0;
    std::atomic<bool> lost{ false }; // the server's process is gone
    std::string lost_error;
    NetMessage reply;                // reused, protected by lock
    std::vector<VideoInfo> clips;    // NET_SERVER_HELLO
    std::deque<Pending> pending;     // protected by lock
    std::deque<Arrived> arrived;     // protected by lock, oldest first
    std::vector<std::vector<uint8_t> > spare_buffers; // payload buffers for reuse, protected by lock
};

class NetClient : public IClip, private NetClient_parameter_storage_t
{
public:
    NetClient(const NetClient_parameter_storage_t& o, IScriptEnvironment* env);
    ~NetClient();

    PVideoFrame __stdcall GetFrame(int n, IScriptEnvironment* env);
    bool __stdcall GetParity(int n);
    void __stdcall GetAudio(void* buf, int64_t start, int64_t count, IScriptEnvironment* env);
    int __stdcall SetCacheHints(int cachehints, int frame_range);
    const VideoInfo& __stdcall GetVideoInfo();

private:
    // the connection to the server (with its NET_SERVER_HELLO read); throws on failure
    std::shared_ptr<NetClientConnection> connect(IScriptEnvironment* env);
    std::shared_ptr<NetClientConnection> take_reverse_connection(IScriptEnvironment* env);
    // sends the request and receives the answer (with the connection's lock held). false: the
    // connection is lost (error tells why); a NET_ERROR answer is returned in reply.
    bool exchange(uint16_t type, const NetWriter& request, NetMessage& reply, std::string& error);
    // receives answers up to the one of request id into reply; the answers of the frames read
    // ahead before it are kept (connection's lock held). false: the connection is lost.
    bool receive_until(uint32_t id, NetMessage& reply, std::string& error);
    bool send_frame_request(int n, uint32_t& id, std::string& error);
    // the read-ahead after a request of frame n (connection's lock held)
    bool read_ahead(int n, std::string& error);
    // the pattern detection (connection's lock held); known: n was read ahead
    void update_pattern(int n, bool known);
    void throw_on_lost(const std::string& error, IScriptEnvironment* env);
    // the frame n from its answer (NET_FRAME; a NET_ERROR is thrown)
    PVideoFrame decode_frame(const NetMessage& reply, int n, IScriptEnvironment* env);
    // throws the error of a lost connection or a NET_ERROR answer
    void throw_reply_error(const NetMessage& reply, IScriptEnvironment* env);
    void throw_lost(IScriptEnvironment* env);

    std::shared_ptr<NetClientConnection> _connection;
    VideoInfo _vi;
    FramePropsCaps _props_caps;
    int _read_ahead; // frames per clip, 0: off

    // the access pattern (as in the AviSynth+ Prefetcher), protected by the connection's lock
    int _last_requested = 0;
    int _pattern = 1;
    int _locked_pattern = 1;
    int _pattern_hits = 0;
    int _pattern_misses = 0;
    bool _locked = false;
    // locked: the farthest frame requested along the pattern (the read-ahead goes on from it), and
    // the requests that fit the pattern since the lock or the last jump: the read-ahead grows with
    // them (a short run after a jump wastes few frames)
    int _farthest = 0;
    int _run = 0;
    // the last requests (a window of NET_DENSE_WINDOW consecutive frames requested out of order
    // locks too: the threads of a host)
    static const int NET_DENSE_WINDOW = 6;
    int _recent[NET_DENSE_WINDOW] = {};
    unsigned _recent_count = 0;
    bool dense_window(int& step, int& farthest) const;
    // the frames delivered last: never read ahead (the host has them; a multithreaded host asks
    // for frames out of order, the read-ahead would fetch them again)
    static const int NET_DELIVERED_HISTORY = 64;
    int _delivered[NET_DELIVERED_HISTORY] = {};
    unsigned _delivered_count = 0;
};
