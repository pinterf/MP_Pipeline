#pragma once

// The network transport's protocol ("MPPN"): framed messages over TCP between MPP_NetClient and
// MPP_NetServer, and the connection request a client sends to the agent (in phase 1 the master
// itself, for its local slaves). See notes/NETWORK_PLAN.md.
//
// Every field is little-endian and fixed width, written field by field (never a C struct copy),
// so the layout does not depend on the compiler or the bitness. All supported platforms are
// little-endian (see the static_assert in FrameProps.h): the values are written as they are.
//
// A message: u32 length (of what follows), u16 type, u16 flags (0), u32 request_id, payload.

#include "avisynth.h"
#include "platform.h"

#include <stdexcept>
#include <stdint.h>
#include <string>
#include <vector>

static const uint32_t NET_MAGIC = 0x4E50504D;          // "MPPN" in memory
static const uint16_t NET_PROTOCOL_VERSION = 1;
static const size_t NET_HEADER_SIZE = 12;               // length, type, flags, request_id
static const size_t NET_MAX_MESSAGE_SIZE = 1u << 30;    // a frame of 8K 16 bit 4:4:4 + alpha fits

// waiting for the server's first message after the connection request
static const unsigned NET_CONNECT_TIMEOUT_MS = 30000;

// the default port of the agent (### remote)
static const int NET_DEFAULT_AGENT_PORT = 22055;

// what a connection to an agent is for (NET_HELLO)
enum NetRole : uint8_t
{
    NET_ROLE_CONTROL = 1, // a master: authenticates with the shared token, starts slaves
    NET_ROLE_DATA = 2,    // a client of a slave's MPP_NetServer: the session token
};

// Opening a connection to an agent (the remote one, or the master for its local slaves):
//   client -> NET_HELLO; agent -> NET_CHALLENGE (or NET_ERROR);
//   control: client -> NET_AUTH; agent -> NET_SESSION (or NET_ERROR), then the control messages
//   data: client -> NET_CONNECT; the agent hands the connection over to the slave, whose server
//         sends NET_SERVER_HELLO (or the agent sends NET_ERROR)
//   reverse data (a server on the master's machine serving a client on the agent's machine; the
//         master opens it and hands it over to its local server): master -> NET_CONNECT_REVERSE;
//         agent -> NET_CONNECTED (or NET_ERROR), then it hands the connection over to the client's
//         slave (when it is started); the server sends NET_SERVER_HELLO
enum NetMessageType : uint16_t
{
    // client -> agent: u32 magic, u16 version, u8 byte order ('l'), u8 role (NetRole)
    NET_HELLO = 1,
    // any direction: string message (the request failed, or the connection is refused)
    NET_ERROR = 2,
    // server -> client, its first message: u16 version, u32 clip count, per clip: VideoInfo
    NET_SERVER_HELLO = 3,
    // agent -> client: the nonce (NET_NONCE_SIZE bytes)
    NET_CHALLENGE = 4,
    // client -> agent (data): string session id, u32 server id (the block's port number),
    // mac = HMAC-SHA256(session token, "MPPN data" nonce session id server id)
    NET_CONNECT = 5,
    // master -> agent (control): mac = HMAC-SHA256(shared token, "MPPN control" nonce)
    NET_AUTH = 6,
    // agent -> master: string session id, string session token, string agent description
    NET_SESSION = 7,
    // master -> agent (data): string session id, u32 client server id (the slave of the client:
    // the server id of its block), u32 stream (the server id of the upstream block),
    // mac = HMAC-SHA256(session token, "MPPN reverse" nonce session id client id stream)
    NET_CONNECT_REVERSE = 8,
    // agent -> master: the reverse connection is accepted
    NET_CONNECTED = 9,

    // master -> agent: u32 server id, string platform ("" or win32 / win64), string script (ANSI,
    // without the MPP_Load function: the agent adds it with its own plugin path), string script
    // name variables (UTF-8 "Name=value\n" lines)
    NET_START_SLAVE = 20,
    // agent -> master: u8 ok, string message (the slave's error when not ok)
    NET_SLAVE_STARTED = 21,
    // master -> agent: the pipeline ends normally, the slaves finish on their own
    NET_END_SESSION = 22,
    // master -> agent, every NET_PING_INTERVAL_MS: the master is alive
    NET_PING = 23,

    // u32 clip, i32 frame -> NET_FRAME: u32 clip, i32 frame, u8 compression (0), u8 plane count,
    // per plane: u32 row size, u32 height; u32 props size; the planes' rows without padding; the
    // property stream (FrameProps.h)
    NET_GET_FRAME = 10,
    NET_FRAME = 11,
    // u32 clip, i32 frame -> NET_PARITY: u8 parity
    NET_GET_PARITY = 12,
    NET_PARITY = 13,
    // u32 clip, i64 start, i64 count -> NET_AUDIO: the samples
    NET_GET_AUDIO = 14,
    NET_AUDIO = 15,
};

// the samples of one NET_GET_AUDIO request at most (the client splits larger requests)
static const uint32_t NET_AUDIO_CHUNK_BYTES = 1024 * 1024;

// the master's heartbeat on the control connection; the agent ends a session that is silent for
// NET_SESSION_TIMEOUT_MS while it waits for a message (not while it starts a slave)
static const unsigned NET_PING_INTERVAL_MS = 1000;
static const unsigned NET_SESSION_TIMEOUT_MS = 10000;
// a new connection has to send its NET_HELLO / NET_AUTH / NET_CONNECT within this time
static const unsigned NET_HANDSHAKE_TIMEOUT_MS = 10000;

class NetWriter
{
public:
    void u8(uint8_t v) { put(&v, 1); }
    void u16(uint16_t v) { put(&v, 2); }
    void u32(uint32_t v) { put(&v, 4); }
    void i32(int32_t v) { put(&v, 4); }
    void i64(int64_t v) { put(&v, 8); }
    void string(const std::string& s) { u32((uint32_t)s.size()); put(s.data(), s.size()); }
    void put(const void* data, size_t size)
    {
        const uint8_t* p = (const uint8_t*)data;
        buffer.insert(buffer.end(), p, p + size);
    }
    std::vector<uint8_t> buffer;
};

// throws std::runtime_error when the message is shorter than its content
class NetReader
{
public:
    NetReader(const uint8_t* data, size_t size) : _p(data), _left(size) {}
    uint8_t u8() { uint8_t v; get(&v, 1); return v; }
    uint16_t u16() { uint16_t v; get(&v, 2); return v; }
    uint32_t u32() { uint32_t v; get(&v, 4); return v; }
    int32_t i32() { int32_t v; get(&v, 4); return v; }
    int64_t i64() { int64_t v; get(&v, 8); return v; }
    std::string string()
    {
        const uint32_t size = u32();
        if (size > _left)
        {
            throw std::runtime_error("Malformed network message.");
        }
        std::string s((const char*)_p, size);
        skip(size);
        return s;
    }
    void get(void* data, size_t size)
    {
        if (size > _left)
        {
            throw std::runtime_error("Malformed network message.");
        }
        memcpy(data, _p, size);
        skip(size);
    }
    const uint8_t* current() const { return _p; }
    size_t left() const { return _left; }
    void skip(size_t size)
    {
        if (size > _left)
        {
            throw std::runtime_error("Malformed network message.");
        }
        _p += size;
        _left -= size;
    }

private:
    const uint8_t* _p;
    size_t _left;
};

struct NetMessage
{
    uint16_t type;
    uint32_t request_id;
    std::vector<uint8_t> payload;
};

// Sends a message: the payload is the concatenation of part1 and part2 (either may be empty), so
// a frame's description and its data go out without copying them together.
bool net_send(platform::Socket& socket, uint16_t type, uint32_t request_id,
    const void* part1, size_t size1, const void* part2, size_t size2, std::string& error_message);

inline bool net_send(platform::Socket& socket, uint16_t type, uint32_t request_id, const NetWriter& w, std::string& error_message)
{
    return net_send(socket, type, request_id, w.buffer.data(), w.buffer.size(), NULL, 0, error_message);
}

bool net_send_error(platform::Socket& socket, uint32_t request_id, const std::string& text);

// Receives the next message; the payload buffer is reused. false: the connection is closed or
// broken, or the message is invalid (error_message tells which).
bool net_receive(platform::Socket& socket, NetMessage& message, std::string& error_message);

// net_receive after waiting at most ms_timeout for the message to begin
bool net_receive_timeout(platform::Socket& socket, NetMessage& message, unsigned ms_timeout, std::string& error_message);

void net_write_video_info(NetWriter& w, const VideoInfo& vi);
VideoInfo net_read_video_info(NetReader& r);

// --- connection opening (see NetMessageType) ------------------------------------------------------

// Client side: sends NET_HELLO with the role and receives the agent's nonce. false: refused or
// broken (error_message: the agent's message or the connection error).
bool net_client_hello(platform::Socket& socket, NetRole role, uint8_t nonce[32], std::string& error_message);

// Agent side: receives the NET_HELLO (checks magic, version, byte order; answers a mismatch with
// NET_ERROR) and sends a new nonce. false: the connection is to be closed.
bool net_agent_hello(platform::Socket& socket, NetRole& role, uint8_t nonce[32], std::string& error_message);

// the macs of NET_AUTH and NET_CONNECT
void net_control_mac(const std::string& token, const uint8_t nonce[32], uint8_t mac[32]);
void net_data_mac(const std::string& session_token, const uint8_t nonce[32], const std::string& session_id,
    uint32_t server_id, uint8_t mac[32]);

void net_reverse_mac(const std::string& session_token, const uint8_t nonce[32], const std::string& session_id,
    uint32_t client_id, uint32_t stream, uint8_t mac[32]);

// a NET_CONNECT or NET_CONNECT_REVERSE request
struct NetConnectRequest
{
    bool reverse = false;
    std::string session_id;
    uint32_t server_id = 0; // NET_CONNECT: the server's; reverse: the client's slave
    uint32_t stream = 0;    // reverse: the upstream server id
    uint8_t mac[32];
    uint32_t request_id = 0;
};

// Agent side of a data connection, after net_agent_hello: reads the NET_CONNECT or
// NET_CONNECT_REVERSE (the caller checks the mac with net_data_mac / net_reverse_mac). false: the
// connection is to be closed.
bool net_agent_read_connect(platform::Socket& socket, NetConnectRequest& request, std::string& error_message);

// Client side of a data connection: hello, NET_CONNECT, then waits for the server's
// NET_SERVER_HELLO (in message). false: error_message tells why.
bool net_open_data_connection(platform::Socket& socket, const std::string& session_id, const std::string& session_token,
    uint32_t server_id, NetMessage& message, std::string& error_message);

// Master side of a reverse data connection: hello, NET_CONNECT_REVERSE, waits for NET_CONNECTED.
// Then the connection is for the local server of the stream. false: error_message tells why.
bool net_open_reverse_connection(platform::Socket& socket, const std::string& session_id, const std::string& session_token,
    uint32_t client_id, uint32_t stream, std::string& error_message);
