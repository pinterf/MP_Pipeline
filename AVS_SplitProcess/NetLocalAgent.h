#pragma once

// The agent part of the master for its local slaves serving over TCP (MPP_TRANSPORT=tcp, or a
// block whose clips are read on another machine): it accepts the MPP_NetClient connections on a
// loopback port, checks the session token and hands each connection over to the slave of the
// requested block, whose MPP_NetServer serves it. It also hands over the reverse connections the
// master opens to the remote agents (the clients on those machines). The remote agent
// (### remote) does the same for its slaves.

#include "platform.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

// the session id of the master's own (local) session
#define NET_LOCAL_SESSION_ID "local"

class NetLocalAgent
{
public:
    // throws std::runtime_error when it can't listen
    explicit NetLocalAgent(const std::string& token);
    ~NetLocalAgent();

    int port() const { return _port; }

    // the slave serving the block with this server id (its port number); input must stay valid
    // until stop()
    void add_slave(int server_id, platform::ChildInput* input);

    // Hands a connection over to the server of the block (a reverse connection the master opened
    // to a remote agent, for a client there). false: error_message tells why.
    bool hand_over(int server_id, platform::Socket& socket, std::string& error_message);

    // stops accepting; afterwards no ChildInput is used any more
    void stop();

private:
    void thread_proc();
    void handle_connection(std::unique_ptr<platform::Socket> socket);

    const std::string _token;
    std::unique_ptr<platform::Socket> _listener;
    int _port;
    std::atomic<bool> _stop;
    std::mutex _lock;
    std::map<int, platform::ChildInput*> _slaves;
    std::thread _thread;
};
