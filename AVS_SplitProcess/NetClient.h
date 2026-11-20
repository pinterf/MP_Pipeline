#pragma once

// MPP_NetClient: a clip of an upstream block, read over TCP (the network transport, see
// NetProtocol.h). It connects to the agent (in phase 1 the master), which hands the connection
// over to the block's MPP_NetServer. One connection per client; the requests of several threads
// take turns on it.

#include "NetClient.def.h"
#include "FrameProps.h"
#include "NetProtocol.h"
#include "avisynth.h"
#include "platform.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>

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
    // sends the request and receives the answer (with _lock held). false: the connection is lost
    // (error tells why); a NET_ERROR answer is returned in reply.
    bool exchange(uint16_t type, const NetWriter& request, NetMessage& reply, std::string& error);
    // throws the error of a lost connection or a NET_ERROR answer
    void throw_reply_error(const NetMessage& reply, IScriptEnvironment* env);
    void throw_lost(IScriptEnvironment* env);

    std::mutex _lock;
    std::unique_ptr<platform::Socket> _socket;
    VideoInfo _vi;
    FramePropsCaps _props_caps;
    uint32_t _next_request_id;
    std::atomic<bool> _lost; // the connection is lost: the server's process is gone
    std::string _lost_error;
    NetMessage _reply;       // reused, protected by _lock
};
