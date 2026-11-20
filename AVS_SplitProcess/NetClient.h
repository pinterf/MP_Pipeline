#pragma once

// MPP_NetClient: a clip of an upstream block, read over TCP (the network transport, see
// NetProtocol.h). Normally it connects to the agent of the server's machine (the remote agent, or
// the master's local agent), which hands the connection over to the block's MPP_NetServer: one
// connection per client. With the session NET_REVERSE_SESSION_ID the server is on the master's
// machine and this client runs on an agent's machine: the master opened the connection (to the
// agent, which handed it over to this slave), and every client of that server in this process
// shares it. The requests of several threads take turns on a connection.

#include "NetClient.def.h"
#include "FrameProps.h"
#include "NetProtocol.h"
#include "avisynth.h"
#include "platform.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// the session parameter of a client whose connection the master opens (see above)
#define NET_REVERSE_SESSION_ID "reverse"

// a connection to a server, used by one client or (reverse) by every client of the server in the
// process
struct NetClientConnection
{
    std::mutex lock;
    std::unique_ptr<platform::Socket> socket;
    uint32_t next_request_id = 0;
    std::atomic<bool> lost{ false }; // the server's process is gone
    std::string lost_error;
    NetMessage reply;                // reused, protected by lock
    std::vector<VideoInfo> clips;    // NET_SERVER_HELLO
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
    // throws the error of a lost connection or a NET_ERROR answer
    void throw_reply_error(const NetMessage& reply, IScriptEnvironment* env);
    void throw_lost(IScriptEnvironment* env);

    std::shared_ptr<NetClientConnection> _connection;
    VideoInfo _vi;
    FramePropsCaps _props_caps;
};
