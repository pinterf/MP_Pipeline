#pragma once

// The master's session with a remote agent (### remote): the authenticated control connection.
// It starts the remote slaves; its heartbeat (NET_PING) keeps them alive. Ending it normally lets
// the slaves finish on their own; closing it otherwise (the master fails or crashes) makes the
// agent kill them.

#include "platform.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

class NetRemoteSession
{
public:
    // connects and authenticates; throws std::runtime_error with a readable message
    NetRemoteSession(const std::string& host, int port, const std::string& token);
    ~NetRemoteSession();

    const std::string& host() const { return _host; }
    int port() const { return _port; }
    const std::string& session_id() const { return _session_id; }
    const std::string& session_token() const { return _session_token; }
    const std::string& agent_description() const { return _agent_description; }

    // Starts a slave on the agent's machine (script: without the MPP_Load function, the agent adds
    // it); false: error_message is the agent's or the slave's message.
    bool start_slave(int server_id, const std::string& platform, const std::string& script,
        const std::string& script_name_vars, std::string& error_message);

    // Opens a data connection for a client on the agent's machine: the slave of the block with
    // client_id (started now or later in this session) reads the clips of the server stream (a
    // block on the master's machine), see NET_CONNECT_REVERSE. The caller hands it over to that
    // server. null: error_message tells why.
    std::unique_ptr<platform::Socket> open_reverse(int client_id, int stream, std::string& error_message);

    // normally: NET_END_SESSION (the slaves finish), otherwise just closed (the agent kills them)
    void end(bool normally);

private:
    void ping_proc();

    const std::string _host;
    const int _port;
    std::unique_ptr<platform::Socket> _socket;
    std::string _session_id;
    std::string _session_token;
    std::string _agent_description;
    std::mutex _send_lock; // the heartbeat and the requests share the connection
    std::mutex _ping_lock;
    std::condition_variable _ping_wake;
    bool _ended;
    std::thread _ping_thread;
};
