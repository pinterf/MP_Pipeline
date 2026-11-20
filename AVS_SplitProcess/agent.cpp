// The agent: the slave executable started with --agent on a machine that runs script blocks of
// remote masters (### remote). It listens on one port (default 22055), authenticates the masters
// (challenge / response with the shared token), starts their slaves and hands the data
// connections over to them. See notes/NETWORK_PLAN.md.
//
// usage: MP_Pipeline.dll.slave.exe --agent [--listen address:port] [--allow list] [--config file]
//        [--max-sessions n]
// The settings come from MP_Pipeline_remote.ini next to the executable (see RemoteConfig.h); the
// command line overrides them. The token: MPP_REMOTE_TOKEN or [security] token.

#include "common.h"
#include "agent.h"
#include "NetAuth.h"
#include "NetProtocol.h"
#include "RemoteConfig.h"
#include "slave_common.h"
#include "slave_start.h"
#include "platform.h"

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <stdarg.h>
#include <string>
#include <thread>
#include <time.h>
#include <vector>

namespace {

void log(const char* format, ...)
{
    static std::mutex lock;
    std::lock_guard<std::mutex> guard(lock);
    const time_t now = time(NULL);
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", localtime(&now));
    printf("%s  ", stamp);
    va_list va;
    va_start(va, format);
    vprintf(format, va);
    va_end(va);
    printf("\n");
    fflush(stdout);
}

// a reverse connection waiting for its client's slave to start
struct ParkedConnection
{
    int client_id;
    uint32_t stream;
    std::unique_ptr<platform::Socket> socket;
};

struct Session
{
    std::string id;
    std::string token;
    std::string peer;
    std::unique_ptr<platform::ChildProcessGroup> group;
    std::mutex lock; // the slaves and their inputs (data connections are handed over concurrently)
    std::map<int, std::unique_ptr<platform::ChildInput> > slaves;
    // the inputs of the running slaves by server id, also of those still starting
    std::map<int, platform::ChildInput*> inputs;
    std::vector<ParkedConnection> parked;
};

struct Agent
{
    std::string token;
    std::vector<AllowRule> allow;
    int max_sessions = 4;
    sys_string executable;  // this program
    std::string description;

    std::mutex lock;
    std::map<std::string, std::shared_ptr<Session> > sessions;

    void handle(std::unique_ptr<platform::Socket> socket, std::string peer);
    void handle_control(platform::Socket& socket, const uint8_t nonce[], const std::string& peer);
    void handle_data(std::unique_ptr<platform::Socket>& socket, const uint8_t nonce[], const std::string& peer);
    void start_slave(Session& session, const NetMessage& request, platform::Socket& socket);
    void end_session(const std::shared_ptr<Session>& session, bool normally, const char* reason);
};

std::string random_hex(size_t bytes)
{
    std::vector<uint8_t> b(bytes);
    if (!platform::random_bytes(b.data(), b.size()))
    {
        return std::string();
    }
    return to_hex(b.data(), b.size());
}

// the plugin next to this executable (for a platform: the other bitness pair)
sys_string plugin_path(const sys_string& executable, const std::string& slave_platform)
{
    const std::string slave_suffix = platform::slave_executable_suffix();
    sys_string plugin = executable;
    if (plugin.size() > slave_suffix.size())
    {
        plugin.resize(plugin.size() - slave_suffix.size());
    }
    const std::string suffix = platform_file_suffix(slave_platform.c_str());
    return plugin + sys_string(suffix.begin(), suffix.end());
}

void Agent::handle(std::unique_ptr<platform::Socket> socket, std::string peer)
{
    socket->set_stream_options();
    NetRole role;
    uint8_t nonce[NET_NONCE_SIZE];
    std::string error;
    if (!net_agent_hello(*socket, role, nonce, error))
    {
        log("%s: refused: %s", peer.c_str(), error.c_str());
        return;
    }
    if (role == NET_ROLE_CONTROL)
    {
        handle_control(*socket, nonce, peer);
    }
    else
    {
        handle_data(socket, nonce, peer);
    }
}

void Agent::handle_control(platform::Socket& socket, const uint8_t nonce[], const std::string& peer)
{
    NetMessage message;
    std::string error;
    if (!net_receive_timeout(socket, message, NET_HANDSHAKE_TIMEOUT_MS, error))
    {
        log("%s: no authentication: %s", peer.c_str(), error.c_str());
        return;
    }
    uint8_t expected[NET_DIGEST_SIZE];
    net_control_mac(token, nonce, expected);
    if (message.type != NET_AUTH || message.payload.size() != NET_DIGEST_SIZE ||
        !equal_constant_time(message.payload.data(), expected, NET_DIGEST_SIZE))
    {
        log("%s: authentication failed (wrong token?)", peer.c_str());
        // slows down guessing
        std::this_thread::sleep_for(std::chrono::seconds(1));
        net_send_error(socket, message.request_id, "authentication failed: the token differs from the agent's");
        return;
    }
    std::shared_ptr<Session> session = std::make_shared<Session>();
    session->id = random_hex(8);
    session->token = random_hex(32);
    session->peer = peer;
    if (session->id.empty() || session->token.empty())
    {
        net_send_error(socket, message.request_id, "agent error: no random numbers");
        return;
    }
    try
    {
        session->group.reset(new platform::ChildProcessGroup());
    } catch (const std::exception& e) {
        net_send_error(socket, message.request_id, std::string("agent error: ") + e.what());
        return;
    }
    {
        std::lock_guard<std::mutex> guard(lock);
        if ((int)sessions.size() >= max_sessions)
        {
            net_send_error(socket, message.request_id, "the agent is busy (max_sessions = " + std::to_string(max_sessions) + ")");
            log("%s: refused: too many sessions", peer.c_str());
            return;
        }
        sessions[session->id] = session;
    }
    NetWriter w;
    w.string(session->id);
    w.string(session->token);
    w.string(description);
    if (!net_send(socket, NET_SESSION, message.request_id, w, error))
    {
        end_session(session, false, "connection lost");
        return;
    }
    log("%s: session %s started", peer.c_str(), session->id.c_str());

    while (true)
    {
        if (!socket.wait_readable(NET_SESSION_TIMEOUT_MS))
        {
            end_session(session, false, "no heartbeat from the master for 10 s");
            return;
        }
        if (!net_receive(socket, message, error))
        {
            end_session(session, false, ("connection to the master lost: " + error).c_str());
            return;
        }
        switch (message.type)
        {
        case NET_PING:
            break;
        case NET_START_SLAVE:
            start_slave(*session, message, socket);
            break;
        case NET_END_SESSION:
            end_session(session, true, "ended by the master");
            return;
        default:
            end_session(session, false, "unknown message");
            return;
        }
    }
}

void Agent::start_slave(Session& session, const NetMessage& request, platform::Socket& socket)
{
    int server_id = 0;
    std::string slave_platform, script, script_name_vars;
    try
    {
        NetReader r(request.payload.data(), request.payload.size());
        server_id = (int)r.u32();
        slave_platform = r.string();
        script = r.string();
        script_name_vars = r.string();
    } catch (const std::runtime_error& e) {
        net_send_error(socket, request.request_id, e.what());
        return;
    }
    if (!platform::supports_other_platforms())
    {
        slave_platform.clear(); // a native slave, as the master does on ARM64 / Linux
    }
    const sys_string plugin = plugin_path(executable, slave_platform);
    const std::string slave_suffix = platform::slave_executable_suffix();
    const sys_string slave_exec = plugin + sys_string(slave_suffix.begin(), slave_suffix.end());
    std::string result;
    bool ok = false;
    if (!platform::file_exists(slave_exec))
    {
        result = "the agent has no slave executable for this platform: " + platform::sys_to_utf8(slave_exec);
    }
    else
    {
        // MP_Pipeline loading itself in the slave: this machine's plugin
        script += "\nfunction MPP_Load() {\n LoadPlugin(\"" + platform::sys_to_ansi(plugin) + "\")\n }\n";
        const sys_string vars = platform::utf8_to_sys(script_name_vars);
        char error_msg[4096];
        // the slave's clients of servers on the master's machine wait for their reverse
        // connections while the script is evaluated: they go over as soon as the slave runs
        auto on_input = [&session, server_id](platform::ChildInput* input) {
            std::lock_guard<std::mutex> guard(session.lock);
            if (!input)
            {
                session.inputs.erase(server_id);
                return;
            }
            session.inputs[server_id] = input;
            for (auto it = session.parked.begin(); it != session.parked.end(); )
            {
                if (it->client_id == server_id)
                {
                    std::string error;
                    if (!input->send_socket(*it->socket, error, it->stream))
                    {
                        log("session %s: unable to hand a connection over to the slave: %s", session.id.c_str(), error.c_str());
                    }
                    it = session.parked.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        };
        std::unique_ptr<platform::ChildInput> input = start_slave_process(slave_exec, script.c_str(),
            vars.empty() ? NULL : vars.c_str(), *session.group, error_msg, sizeof(error_msg), on_input);
        if (input)
        {
            std::lock_guard<std::mutex> guard(session.lock);
            session.slaves[server_id] = std::move(input);
            ok = true;
        }
        else
        {
            result = error_msg;
        }
    }
    log("session %s: slave for block server %d%s%s: %s", session.id.c_str(), server_id,
        slave_platform.empty() ? "" : ", platform ", slave_platform.c_str(), ok ? "started" : result.c_str());
    NetWriter w;
    w.u8(ok ? 1 : 0);
    w.string(result);
    std::string error;
    net_send(socket, NET_SLAVE_STARTED, request.request_id, w, error);
}

void Agent::end_session(const std::shared_ptr<Session>& session, bool normally, const char* reason)
{
    {
        std::lock_guard<std::mutex> guard(lock);
        sessions.erase(session->id);
    }
    std::lock_guard<std::mutex> guard(session->lock);
    // closing their stdin tells the slaves to exit; a session that ended abnormally (the master
    // is gone) kills them
    session->inputs.clear();
    session->slaves.clear();
    session->parked.clear();
    session->group->set_kill_on_destroy(!normally);
    session->group.reset();
    log("session %s: %s%s", session->id.c_str(), reason, normally ? "" : ", slaves killed");
}

void Agent::handle_data(std::unique_ptr<platform::Socket>& socket, const uint8_t nonce[], const std::string& peer)
{
    std::string error;
    NetConnectRequest request;
    if (!net_agent_read_connect(*socket, request, error))
    {
        log("%s: data connection refused: %s", peer.c_str(), error.c_str());
        return;
    }
    std::shared_ptr<Session> session;
    {
        std::lock_guard<std::mutex> guard(lock);
        auto it = sessions.find(request.session_id);
        if (it != sessions.end())
        {
            session = it->second;
        }
    }
    uint8_t expected[NET_DIGEST_SIZE];
    if (session)
    {
        if (request.reverse)
        {
            net_reverse_mac(session->token, nonce, request.session_id, request.server_id, request.stream, expected);
        }
        else
        {
            net_data_mac(session->token, nonce, request.session_id, request.server_id, expected);
        }
    }
    if (!session || !equal_constant_time(request.mac, expected, NET_DIGEST_SIZE))
    {
        log("%s: data connection refused: unknown session or wrong session token", peer.c_str());
        net_send_error(*socket, request.request_id, "connection refused (unknown or ended session)");
        return;
    }
    if (request.reverse)
    {
        // from the master: a server there for a client of this session's slave (started now or
        // soon); the server speaks first, so the connection only has to reach the slave
        if (request.stream == 0 || !net_send(*socket, NET_CONNECTED, request.request_id, NULL, 0, NULL, 0, error))
        {
            return;
        }
        std::lock_guard<std::mutex> guard(session->lock);
        auto it = session->inputs.find((int)request.server_id);
        if (it == session->inputs.end())
        {
            ParkedConnection parked;
            parked.client_id = (int)request.server_id;
            parked.stream = request.stream;
            parked.socket = std::move(socket);
            session->parked.push_back(std::move(parked));
            return;
        }
        if (!it->second->send_socket(*socket, error, request.stream))
        {
            log("session %s: unable to hand a connection over to the slave: %s", session->id.c_str(), error.c_str());
        }
        return;
    }
    std::lock_guard<std::mutex> guard(session->lock);
    auto it = session->inputs.find((int)request.server_id);
    if (it == session->inputs.end())
    {
        net_send_error(*socket, request.request_id, "no server for block " + std::to_string(request.server_id));
        return;
    }
    if (!it->second->send_socket(*socket, error))
    {
        net_send_error(*socket, request.request_id, "unable to hand the connection over to the slave: " + error);
        return;
    }
}

void usage()
{
    printf("usage: MP_Pipeline.dll.slave.exe --agent [--listen address:port] [--allow list] [--config file] [--max-sessions n]\n"
        "  The settings come from " REMOTE_CONFIG_FILE_NAME " next to this program (sections [agent], [security]);\n"
        "  the command line overrides them. The token: MPP_REMOTE_TOKEN or [security] token.\n"
        "  The agent runs any script its masters send: run it on a trusted network only, never\n"
        "  reachable from the internet, as a normal user.\n");
}

} // namespace

int agent_main(int argc, char** argv)
{
    std::string listen_text, allow_text, max_sessions_text;
    for (int i = 2; i < argc; i++)
    {
        const std::string a = argv[i];
        const bool has_value = i + 1 < argc;
        if (a == "--listen" && has_value) { listen_text = argv[++i]; }
        else if (a == "--allow" && has_value) { allow_text = argv[++i]; }
        else if (a == "--config" && has_value) { platform::set_environment_variable("MPP_REMOTE_CONFIG", argv[++i]); }
        else if (a == "--max-sessions" && has_value) { max_sessions_text = argv[++i]; }
        else { usage(); return 2; }
    }
    IniFile ini;
    std::string error;
    const sys_string config_path = remote_config_path();
    if (!ini.load(config_path, error))
    {
        printf("%s\n", error.c_str());
        return 2;
    }
    Agent agent;
    agent.executable = platform::module_path();
    agent.description = std::string("MP_Pipeline agent, ") + CURRENT_PLATFORM;
    agent.token = remote_token(ini);
    if (agent.token.empty())
    {
        printf("No token: set [security] token in %s, or MPP_REMOTE_TOKEN.\n", platform::sys_to_utf8(config_path).c_str());
        return 2;
    }
    if (listen_text.empty())
    {
        listen_text = ini.get("agent", "listen");
    }
    if (listen_text.empty())
    {
        listen_text = "0.0.0.0";
    }
    if (allow_text.empty())
    {
        allow_text = ini.get("agent", "allow");
    }
    if (allow_text.empty())
    {
        allow_text = "127.0.0.1, ::1"; // this machine only, unless configured
    }
    if (max_sessions_text.empty())
    {
        max_sessions_text = ini.get("agent", "max_sessions");
    }
    if (!max_sessions_text.empty())
    {
        agent.max_sessions = atoi(max_sessions_text.c_str());
        if (agent.max_sessions < 1)
        {
            agent.max_sessions = 1;
        }
    }
    if (!parse_allow_list(allow_text, agent.allow, error))
    {
        printf("%s\n", error.c_str());
        return 2;
    }
    HostPort listen_at;
    if (!parse_host_port(listen_text, NET_DEFAULT_AGENT_PORT, listen_at))
    {
        printf("Invalid listening address: %s\n", listen_text.c_str());
        return 2;
    }
    std::unique_ptr<platform::Socket> listener = platform::Socket::listen(listen_at.host.c_str(), listen_at.port, error);
    if (!listener)
    {
        printf("%s\n", error.c_str());
        return 3;
    }
    log("%s listening on %s:%d, allowed: %s, max. %d sessions (config: %s%s)", agent.description.c_str(),
        listen_at.host.c_str(), listen_at.port, allow_text.c_str(), agent.max_sessions,
        platform::sys_to_utf8(config_path).c_str(), ini.loaded() ? "" : ", not found");

    while (true)
    {
        std::unique_ptr<platform::Socket> socket = listener->accept(platform::WAIT_INFINITE, error);
        if (!socket)
        {
            if (!error.empty())
            {
                log("accept: %s", error.c_str());
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }
        platform::NetAddress peer;
        if (!socket->peer_address(peer) || !address_allowed(agent.allow, peer))
        {
            log("%s: not in the allow list, closed", peer.text().c_str());
            continue;
        }
        try
        {
            std::thread([&agent](std::unique_ptr<platform::Socket> s, std::string p) {
                agent.handle(std::move(s), p);
            }, std::move(socket), peer.text()).detach();
        } catch (const std::exception& e) {
            log("unable to start a thread: %s", e.what());
        }
    }
}
