#pragma once

// MPP_NetServer: serves the clips of a slave's script block over TCP (the network transport, see
// NetProtocol.h). It never listens: the master (or agent) hands every client connection over to
// this process (platform::take_handed_over_socket). One thread per connection; the clips are
// read through a FrameFetcher (prefetching), as in MPP_SharedMemoryServer.

#include "NetServer.def.h"
#include "FrameFetcher.h"
#include "FrameProps.h"
#include "NetProtocol.h"
#include "platform.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

class NetServer : private NetServer_parameter_storage_t, public GenericVideoFilter
{
public:
    NetServer(const PClip clips[], int clip_count, const VideoInfo vi_array[], const NetServer_parameter_storage_t& o, IScriptEnvironment* env);
    ~NetServer();

    PVideoFrame __stdcall GetFrame(int n, IScriptEnvironment* env);
    bool __stdcall GetParity(int n);

private:
    void accept_proc();
    void connection_proc(platform::Socket* socket);
    // false: the connection is to be closed
    bool handle_request(platform::Socket& socket, const NetMessage& request, std::vector<uint8_t>& buffer);
    bool send_frame(platform::Socket& socket, uint32_t request_id, int clip_index, int n, std::vector<uint8_t>& buffer);

    IScriptEnvironment* _env;
    FrameFetcher _fetcher;
    // the fetcher serves one request at a time (as the shared memory server's single thread)
    std::mutex _fetcher_lock;
    // what the clients see: the clips' VideoInfo, without audio with "### audio: off"
    std::vector<VideoInfo> _vi;
    FramePropsCaps _props_caps;
    std::atomic<bool> _shutdown;
    std::thread _accept_thread;
    std::mutex _connections_lock;
    std::vector<std::unique_ptr<platform::Socket> > _sockets;
    std::vector<std::thread> _connection_threads;
};
