#include "common.h"
#include "NetLocalAgent.h"
#include "NetAuth.h"
#include "NetProtocol.h"

#include <stdexcept>

NetLocalAgent::NetLocalAgent(const std::string& token) :
    _token(token),
    _port(0),
    _stop(false)
{
    std::string error;
    _listener = platform::Socket::listen_loopback(_port, error);
    if (!_listener)
    {
        throw std::runtime_error("Unable to listen on 127.0.0.1: " + error);
    }
    _thread = std::thread([this] { thread_proc(); });
}

NetLocalAgent::~NetLocalAgent()
{
    stop();
}

void NetLocalAgent::stop()
{
    _stop = true;
    if (_thread.joinable())
    {
        _thread.join();
    }
    std::lock_guard<std::mutex> guard(_lock);
    _slaves.clear();
}

void NetLocalAgent::add_slave(int server_id, platform::ChildInput* input)
{
    std::lock_guard<std::mutex> guard(_lock);
    _slaves[server_id] = input;
}

void NetLocalAgent::thread_proc()
{
    while (!_stop)
    {
        std::string error;
        std::unique_ptr<platform::Socket> socket = _listener->accept(100, error);
        if (socket)
        {
            handle_connection(std::move(socket));
        }
    }
}

void NetLocalAgent::handle_connection(std::unique_ptr<platform::Socket> socket)
{
    std::string error;
    NetRole role;
    uint8_t nonce[NET_NONCE_SIZE];
    if (!net_agent_hello(*socket, role, nonce, error))
    {
        return; // not a client of ours: closed
    }
    if (role != NET_ROLE_DATA)
    {
        net_send_error(*socket, 0, "this is not a remote agent");
        return;
    }
    std::string session_id;
    uint32_t server_id = 0, request_id = 0;
    uint8_t mac[NET_DIGEST_SIZE], expected[NET_DIGEST_SIZE];
    if (!net_agent_read_connect(*socket, session_id, server_id, mac, request_id, error))
    {
        return;
    }
    net_data_mac(_token, nonce, session_id, server_id, expected);
    if (session_id != NET_LOCAL_SESSION_ID || !equal_constant_time(mac, expected, NET_DIGEST_SIZE))
    {
        net_send_error(*socket, request_id, "connection refused (wrong session)");
        return;
    }
    std::lock_guard<std::mutex> guard(_lock);
    auto it = _slaves.find((int)server_id);
    if (it == _slaves.end())
    {
        net_send_error(*socket, request_id, "no server for block " + std::to_string(server_id));
        return;
    }
    // the slave gets its own copy; ours is closed when leaving: from then on the connection
    // belongs to the client and the slave only
    if (!it->second->send_socket(*socket, error))
    {
        net_send_error(*socket, request_id, "unable to hand the connection over to the slave: " + error);
    }
}
