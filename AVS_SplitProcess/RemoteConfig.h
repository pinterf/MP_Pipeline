#pragma once

// The configuration of the network option (### remote and the agent): MP_Pipeline_remote.ini next
// to the plugin / slave executable (or the file in MPP_REMOTE_CONFIG), see notes/NETWORK_PLAN.md.
//
//   [hosts]                 the master: names for ### remote
//   render1 = 192.168.1.20:22055
//   [security]
//   token = <long random text, the same on the master and the agent machines>
//   [agent]                 the agent (MP_Pipeline.dll.slave.exe --agent)
//   listen = 0.0.0.0:22055
//   allow = 192.168.1.0/24, 10.0.0.5     (default: this machine only, 127.0.0.1 and ::1)
//   max_sessions = 4
//
// MPP_REMOTE_TOKEN in the environment overrides the token of the file.

#include "platform.h"
#include "SystemChar.h"

#include <map>
#include <string>
#include <vector>

#define REMOTE_CONFIG_FILE_NAME "MP_Pipeline_remote.ini"

class IniFile
{
public:
    // false: the file can't be read (a missing file is not an error: loaded stays false)
    bool load(const sys_string& path, std::string& error_message);
    bool loaded() const { return _loaded; }
    // "" when missing; section and key are case-insensitive
    std::string get(const std::string& section, const std::string& key) const;

private:
    bool _loaded = false;
    std::map<std::string, std::string> _values; // "section/key" (lowercase) -> value
};

// MPP_REMOTE_CONFIG, or MP_Pipeline_remote.ini in the folder of this module (plugin or executable)
sys_string remote_config_path();

// the shared token: MPP_REMOTE_TOKEN, or [security] token
std::string remote_token(const IniFile& ini);

struct HostPort
{
    std::string host;
    int port = 0;
};

// "name", "name:port", "1.2.3.4:port", "[::1]:port", "::1" (an IPv6 address without a port).
// false: invalid.
bool parse_host_port(const std::string& text, int default_port, HostPort& result);

// a "### remote:" value: an alias of [hosts] or host[:port]
bool resolve_remote_host(const IniFile& ini, const std::string& text, int default_port, HostPort& result, std::string& error_message);

struct AllowRule
{
    platform::NetAddress address;
    int prefix_bits = 0;
};

// "192.168.1.0/24, 10.0.0.5, ::1" (empty: no rule). false: error_message names the bad entry.
bool parse_allow_list(const std::string& text, std::vector<AllowRule>& rules, std::string& error_message);
bool address_allowed(const std::vector<AllowRule>& rules, const platform::NetAddress& address);
