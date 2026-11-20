#include "common.h"
#include "NetRemoteSession.h"
#include "NetAuth.h"
#include "NetProtocol.h"
#include "RemoteConfig.h"

#include <chrono>
#include <stdexcept>

static std::string message_text(const NetMessage& message)
{
    try
    {
        NetReader r(message.payload.data(), message.payload.size());
        return r.string();
    } catch (const std::runtime_error&) {
        return "unknown error";
    }
}

NetRemoteSession::NetRemoteSession(const std::string& host, int port, const std::string& token) :
    _host(host),
    _port(port),
    _ended(false)
{
    if (token.empty())
    {
        throw std::runtime_error("no token: set it in the [security] section of " REMOTE_CONFIG_FILE_NAME
            " or in MPP_REMOTE_TOKEN (the same as on the agent's machine)");
    }
    std::string error;
    _socket = platform::Socket::connect(host.c_str(), port, 10000, error);
    if (!_socket)
    {
        throw std::runtime_error(error + " (is the agent running there: MP_Pipeline.dll.slave.exe --agent?)");
    }
    _socket->set_stream_options();
    uint8_t nonce[NET_NONCE_SIZE];
    if (!net_client_hello(*_socket, NET_ROLE_CONTROL, nonce, error))
    {
        throw std::runtime_error(error);
    }
    uint8_t mac[NET_DIGEST_SIZE];
    net_control_mac(token, nonce, mac);
    NetMessage reply;
    if (!net_send(*_socket, NET_AUTH, 0, mac, sizeof(mac), NULL, 0, error) ||
        !net_receive_timeout(*_socket, reply, NET_HANDSHAKE_TIMEOUT_MS, error))
    {
        throw std::runtime_error(error);
    }
    if (reply.type == NET_ERROR)
    {
        throw std::runtime_error(message_text(reply));
    }
    try
    {
        NetReader r(reply.payload.data(), reply.payload.size());
        if (reply.type != NET_SESSION)
        {
            throw std::runtime_error("unexpected answer");
        }
        _session_id = r.string();
        _session_token = r.string();
        _agent_description = r.string();
    } catch (const std::runtime_error& e) {
        throw std::runtime_error(std::string("agent: ") + e.what());
    }
    _ping_thread = std::thread([this] { ping_proc(); });
}

NetRemoteSession::~NetRemoteSession()
{
    end(false);
}

void NetRemoteSession::ping_proc()
{
    std::unique_lock<std::mutex> guard(_ping_lock);
    while (!_ended)
    {
        _ping_wake.wait_for(guard, std::chrono::milliseconds(NET_PING_INTERVAL_MS));
        if (_ended)
        {
            break;
        }
        std::lock_guard<std::mutex> send_guard(_send_lock);
        std::string error;
        net_send(*_socket, NET_PING, 0, NULL, 0, NULL, 0, error);
    }
}

bool NetRemoteSession::start_slave(int server_id, const std::string& platform, const std::string& script,
    const std::string& script_name_vars, std::string& error_message)
{
    NetWriter w;
    w.u32((uint32_t)server_id);
    w.string(platform);
    w.string(script);
    w.string(script_name_vars);
    {
        std::lock_guard<std::mutex> guard(_send_lock);
        if (!net_send(*_socket, NET_START_SLAVE, (uint32_t)server_id, w, error_message))
        {
            error_message = "connection to the agent lost: " + error_message;
            return false;
        }
    }
    // only this thread receives on the control connection; a slave may take long to start (e.g.
    // a source filter indexing): no timeout
    NetMessage reply;
    if (!net_receive(*_socket, reply, error_message))
    {
        error_message = "connection to the agent lost: " + error_message;
        return false;
    }
    if (reply.type == NET_ERROR)
    {
        error_message = message_text(reply);
        return false;
    }
    try
    {
        NetReader r(reply.payload.data(), reply.payload.size());
        if (reply.type != NET_SLAVE_STARTED)
        {
            throw std::runtime_error("unexpected answer from the agent");
        }
        const bool ok = r.u8() != 0;
        error_message = r.string();
        return ok;
    } catch (const std::runtime_error& e) {
        error_message = e.what();
        return false;
    }
}

std::unique_ptr<platform::Socket> NetRemoteSession::open_reverse(int client_id, int stream, std::string& error_message)
{
    std::unique_ptr<platform::Socket> socket = platform::Socket::connect(_host.c_str(), _port, 10000, error_message);
    if (!socket)
    {
        return nullptr;
    }
    socket->set_stream_options();
    if (!net_open_reverse_connection(*socket, _session_id, _session_token, (uint32_t)client_id, (uint32_t)stream, error_message))
    {
        return nullptr;
    }
    return socket;
}

void NetRemoteSession::end(bool normally)
{
    {
        std::lock_guard<std::mutex> guard(_ping_lock);
        if (_ended)
        {
            return;
        }
        _ended = true;
    }
    _ping_wake.notify_all();
    if (_ping_thread.joinable())
    {
        _ping_thread.join();
    }
    if (_socket && normally)
    {
        std::string error;
        net_send(*_socket, NET_END_SESSION, 0, NULL, 0, NULL, 0, error);
    }
    _socket.reset();
}
