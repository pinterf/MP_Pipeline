#include "common.h"
#include "NetProtocol.h"
#include "NetAuth.h"

bool net_send(platform::Socket& socket, uint16_t type, uint32_t request_id,
    const void* part1, size_t size1, const void* part2, size_t size2, std::string& error_message)
{
    const size_t payload_size = size1 + size2;
    if (payload_size > NET_MAX_MESSAGE_SIZE)
    {
        error_message = "Network message too large.";
        return false;
    }
    uint8_t header[NET_HEADER_SIZE];
    const uint32_t length = (uint32_t)(NET_HEADER_SIZE - 4 + payload_size);
    const uint16_t flags = 0;
    memcpy(header, &length, 4);
    memcpy(header + 4, &type, 2);
    memcpy(header + 6, &flags, 2);
    memcpy(header + 8, &request_id, 4);
    // a small message goes out in one send (TCP_NODELAY: no extra packets)
    if (size1 + size2 <= 4096)
    {
        uint8_t buffer[NET_HEADER_SIZE + 4096];
        memcpy(buffer, header, NET_HEADER_SIZE);
        if (size1)
        {
            memcpy(buffer + NET_HEADER_SIZE, part1, size1);
        }
        if (size2)
        {
            memcpy(buffer + NET_HEADER_SIZE + size1, part2, size2);
        }
        return socket.send_all(buffer, NET_HEADER_SIZE + payload_size, error_message);
    }
    return socket.send_all(header, NET_HEADER_SIZE, error_message) &&
        (size1 == 0 || socket.send_all(part1, size1, error_message)) &&
        (size2 == 0 || socket.send_all(part2, size2, error_message));
}

bool net_send_error(platform::Socket& socket, uint32_t request_id, const std::string& text)
{
    NetWriter w;
    w.string(text.size() > 4000 ? text.substr(0, 4000) : text);
    std::string ignored;
    return net_send(socket, NET_ERROR, request_id, w, ignored);
}

bool net_receive(platform::Socket& socket, NetMessage& message, std::string& error_message)
{
    uint8_t header[NET_HEADER_SIZE];
    if (!socket.receive_all(header, NET_HEADER_SIZE, error_message))
    {
        return false;
    }
    uint32_t length;
    memcpy(&length, header, 4);
    memcpy(&message.type, header + 4, 2);
    memcpy(&message.request_id, header + 8, 4);
    if (length < NET_HEADER_SIZE - 4 || length - (NET_HEADER_SIZE - 4) > NET_MAX_MESSAGE_SIZE)
    {
        error_message = "Invalid network message.";
        return false;
    }
    const size_t payload_size = length - (NET_HEADER_SIZE - 4);
    message.payload.resize(payload_size);
    return payload_size == 0 || socket.receive_all(message.payload.data(), payload_size, error_message);
}

void net_write_video_info(NetWriter& w, const VideoInfo& vi)
{
    w.i32(vi.width);
    w.i32(vi.height);
    w.u32(vi.fps_numerator);
    w.u32(vi.fps_denominator);
    w.i32(vi.num_frames);
    w.i32(vi.pixel_type);
    w.i32(vi.audio_samples_per_second);
    w.i32(vi.sample_type);
    w.i64(vi.num_audio_samples);
    w.i32(vi.nchannels);
    w.i32(vi.image_type);
}

VideoInfo net_read_video_info(NetReader& r)
{
    VideoInfo vi;
    memset(&vi, 0, sizeof(vi));
    vi.width = r.i32();
    vi.height = r.i32();
    vi.fps_numerator = r.u32();
    vi.fps_denominator = r.u32();
    vi.num_frames = r.i32();
    vi.pixel_type = r.i32();
    vi.audio_samples_per_second = r.i32();
    vi.sample_type = r.i32();
    vi.num_audio_samples = r.i64();
    vi.nchannels = r.i32();
    vi.image_type = r.i32();
    return vi;
}

bool net_receive_timeout(platform::Socket& socket, NetMessage& message, unsigned ms_timeout, std::string& error_message)
{
    if (!socket.wait_readable(ms_timeout))
    {
        error_message = "no answer (timeout)";
        return false;
    }
    return net_receive(socket, message, error_message);
}

static std::string error_text_of(const NetMessage& message)
{
    try
    {
        NetReader r(message.payload.data(), message.payload.size());
        return r.string();
    } catch (const std::runtime_error&) {
        return "unknown error";
    }
}

bool net_client_hello(platform::Socket& socket, NetRole role, uint8_t nonce[32], std::string& error_message)
{
    NetWriter w;
    w.u32(NET_MAGIC);
    w.u16(NET_PROTOCOL_VERSION);
    w.u8('l'); // byte order
    w.u8((uint8_t)role);
    NetMessage reply;
    if (!net_send(socket, NET_HELLO, 0, w, error_message))
    {
        return false;
    }
    if (!net_receive_timeout(socket, reply, NET_HANDSHAKE_TIMEOUT_MS, error_message))
    {
        // the agent closes the connection of an address it does not allow without an answer
        error_message = "the agent closed the connection (" + error_message + "): is this machine in its allow list?";
        return false;
    }
    if (reply.type == NET_ERROR)
    {
        error_message = error_text_of(reply);
        return false;
    }
    if (reply.type != NET_CHALLENGE || reply.payload.size() != NET_NONCE_SIZE)
    {
        error_message = "not an MP_Pipeline agent";
        return false;
    }
    memcpy(nonce, reply.payload.data(), NET_NONCE_SIZE);
    return true;
}

bool net_agent_hello(platform::Socket& socket, NetRole& role, uint8_t nonce[32], std::string& error_message)
{
    NetMessage hello;
    if (!net_receive_timeout(socket, hello, NET_HANDSHAKE_TIMEOUT_MS, error_message))
    {
        return false;
    }
    try
    {
        NetReader r(hello.payload.data(), hello.payload.size());
        if (hello.type != NET_HELLO || r.u32() != NET_MAGIC)
        {
            error_message = "not an MP_Pipeline client";
            return false; // no answer: it does not speak our protocol
        }
        const uint16_t version = r.u16();
        const uint8_t byte_order = r.u8();
        role = (NetRole)r.u8();
        if (version != NET_PROTOCOL_VERSION)
        {
            error_message = "protocol version " + std::to_string(version) + ", the agent has " +
                std::to_string(NET_PROTOCOL_VERSION) + " (use the same MP_Pipeline version on both machines)";
            net_send_error(socket, hello.request_id, error_message);
            return false;
        }
        if (byte_order != 'l')
        {
            error_message = "big-endian machines are not supported";
            net_send_error(socket, hello.request_id, error_message);
            return false;
        }
        if (role != NET_ROLE_CONTROL && role != NET_ROLE_DATA)
        {
            error_message = "unknown connection role";
            net_send_error(socket, hello.request_id, error_message);
            return false;
        }
    } catch (const std::runtime_error&) {
        error_message = "malformed hello";
        return false;
    }
    if (!platform::random_bytes(nonce, NET_NONCE_SIZE))
    {
        error_message = "no random numbers";
        net_send_error(socket, hello.request_id, "agent error: " + error_message);
        return false;
    }
    return net_send(socket, NET_CHALLENGE, hello.request_id, nonce, NET_NONCE_SIZE, NULL, 0, error_message);
}

void net_control_mac(const std::string& token, const uint8_t nonce[32], uint8_t mac[32])
{
    std::string data = "MPPN control";
    data.append((const char*)nonce, NET_NONCE_SIZE);
    hmac_sha256(token.data(), token.size(), data.data(), data.size(), mac);
}

void net_data_mac(const std::string& session_token, const uint8_t nonce[32], const std::string& session_id,
    uint32_t server_id, uint8_t mac[32])
{
    std::string data = "MPPN data";
    data.append((const char*)nonce, NET_NONCE_SIZE);
    data += session_id;
    data.append((const char*)&server_id, 4);
    hmac_sha256(session_token.data(), session_token.size(), data.data(), data.size(), mac);
}

void net_reverse_mac(const std::string& session_token, const uint8_t nonce[32], const std::string& session_id,
    uint32_t client_id, uint32_t stream, uint8_t mac[32])
{
    std::string data = "MPPN reverse";
    data.append((const char*)nonce, NET_NONCE_SIZE);
    data += session_id;
    data.append((const char*)&client_id, 4);
    data.append((const char*)&stream, 4);
    hmac_sha256(session_token.data(), session_token.size(), data.data(), data.size(), mac);
}

bool net_open_reverse_connection(platform::Socket& socket, const std::string& session_id, const std::string& session_token,
    uint32_t client_id, uint32_t stream, std::string& error_message)
{
    uint8_t nonce[NET_NONCE_SIZE];
    if (!net_client_hello(socket, NET_ROLE_DATA, nonce, error_message))
    {
        return false;
    }
    uint8_t mac[NET_DIGEST_SIZE];
    net_reverse_mac(session_token, nonce, session_id, client_id, stream, mac);
    NetWriter w;
    w.string(session_id);
    w.u32(client_id);
    w.u32(stream);
    w.put(mac, sizeof(mac));
    NetMessage message;
    if (!net_send(socket, NET_CONNECT_REVERSE, 0, w, error_message) ||
        !net_receive_timeout(socket, message, NET_HANDSHAKE_TIMEOUT_MS, error_message))
    {
        return false;
    }
    if (message.type == NET_ERROR)
    {
        error_message = error_text_of(message);
        return false;
    }
    if (message.type != NET_CONNECTED)
    {
        error_message = "unexpected answer";
        return false;
    }
    return true;
}

bool net_open_data_connection(platform::Socket& socket, const std::string& session_id, const std::string& session_token,
    uint32_t server_id, NetMessage& message, std::string& error_message)
{
    uint8_t nonce[NET_NONCE_SIZE];
    if (!net_client_hello(socket, NET_ROLE_DATA, nonce, error_message))
    {
        return false;
    }
    uint8_t mac[NET_DIGEST_SIZE];
    net_data_mac(session_token, nonce, session_id, server_id, mac);
    NetWriter w;
    w.string(session_id);
    w.u32(server_id);
    w.put(mac, sizeof(mac));
    if (!net_send(socket, NET_CONNECT, 0, w, error_message) ||
        !net_receive_timeout(socket, message, NET_CONNECT_TIMEOUT_MS, error_message))
    {
        return false;
    }
    if (message.type == NET_ERROR)
    {
        error_message = error_text_of(message);
        return false;
    }
    if (message.type != NET_SERVER_HELLO)
    {
        error_message = "unexpected answer";
        return false;
    }
    return true;
}

bool net_agent_read_connect(platform::Socket& socket, NetConnectRequest& result, std::string& error_message)
{
    NetMessage request;
    if (!net_receive_timeout(socket, request, NET_HANDSHAKE_TIMEOUT_MS, error_message))
    {
        return false;
    }
    result.request_id = request.request_id;
    if (request.type != NET_CONNECT && request.type != NET_CONNECT_REVERSE)
    {
        error_message = "unexpected request";
        return false;
    }
    result.reverse = request.type == NET_CONNECT_REVERSE;
    try
    {
        NetReader r(request.payload.data(), request.payload.size());
        result.session_id = r.string();
        result.server_id = r.u32();
        if (result.reverse)
        {
            result.stream = r.u32();
        }
        r.get(result.mac, NET_DIGEST_SIZE);
    } catch (const std::runtime_error&) {
        error_message = "malformed connection request";
        return false;
    }
    return true;
}
