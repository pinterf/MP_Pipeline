#include "common.h"
#include "RemoteConfig.h"

#include <sstream>
#include <stdio.h>
#include <stdlib.h>

static std::string to_lower(std::string s)
{
    for (char& c : s)
    {
        if (c >= 'A' && c <= 'Z')
        {
            c = (char)(c - 'A' + 'a');
        }
    }
    return s;
}

static std::string trim(const std::string& s)
{
    const size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos)
    {
        return std::string();
    }
    const size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

// A numeric IPv6 address ("::1", "fe80::1:2", "::ffff:1.2.3.4") without the system: Windows XP
// without its IPv6 stack can't parse one, but an allow list entry must not depend on that.
static bool parse_ipv6_text(const std::string& text, uint8_t bytes[16])
{
    uint16_t head[8], tail[8];
    int head_count = 0, tail_count = 0;
    bool gap = false;
    size_t i = 0;
    if (text.compare(0, 2, "::") == 0)
    {
        gap = true;
        i = 2;
    }
    while (i < text.size())
    {
        const size_t end = text.find(':', i);
        const std::string group = text.substr(i, end == std::string::npos ? std::string::npos : end - i);
        if (group.find('.') != std::string::npos)
        {
            // an IPv4 tail: the last two groups
            unsigned a, b, c, d;
            char extra;
            if (end != std::string::npos || sscanf(group.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4 ||
                a > 255 || b > 255 || c > 255 || d > 255)
            {
                return false;
            }
            uint16_t* groups = gap ? tail : head;
            int& count = gap ? tail_count : head_count;
            if (count > 6)
            {
                return false;
            }
            groups[count++] = (uint16_t)(a << 8 | b);
            groups[count++] = (uint16_t)(c << 8 | d);
            break;
        }
        if (group.empty() || group.size() > 4 || group.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        {
            return false;
        }
        uint16_t* groups = gap ? tail : head;
        int& count = gap ? tail_count : head_count;
        if (count >= 8)
        {
            return false;
        }
        groups[count++] = (uint16_t)strtoul(group.c_str(), nullptr, 16);
        if (end == std::string::npos)
        {
            break;
        }
        i = end + 1;
        if (text.compare(end, 2, "::") == 0)
        {
            if (gap)
            {
                return false; // a second "::"
            }
            gap = true;
            i = end + 2;
        }
    }
    if ((gap && head_count + tail_count > 7) || (!gap && head_count != 8))
    {
        return false;
    }
    uint16_t all[8] = {};
    for (int k = 0; k < head_count; k++)
    {
        all[k] = head[k];
    }
    for (int k = 0; k < tail_count; k++)
    {
        all[8 - tail_count + k] = tail[k];
    }
    for (int k = 0; k < 8; k++)
    {
        bytes[2 * k] = (uint8_t)(all[k] >> 8);
        bytes[2 * k + 1] = (uint8_t)(all[k] & 0xFF);
    }
    return true;
}

bool IniFile::load(const sys_string& path, std::string& error_message)
{
    _loaded = false;
    _values.clear();
    if (!platform::file_exists(path))
    {
        return true;
    }
#ifdef _WIN32
    FILE* f = _wfopen(path.c_str(), L"rb");
#else
    FILE* f = fopen(path.c_str(), "rb");
#endif
    if (!f)
    {
        error_message = "Unable to read " + platform::sys_to_utf8(path);
        return false;
    }
    std::string content;
    char buffer[4096];
    size_t n;
    while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0)
    {
        content.append(buffer, n);
    }
    fclose(f);
    std::stringstream in(content);
    std::string section;
    std::string line;
    while (std::getline(in, line))
    {
        // comments: whole lines, or after whitespace
        size_t comment = std::string::npos;
        for (size_t i = 0; i < line.size(); i++)
        {
            if ((line[i] == ';' || line[i] == '#') && (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t'))
            {
                comment = i;
                break;
            }
        }
        line = trim(comment == std::string::npos ? line : line.substr(0, comment));
        if (line.empty())
        {
            continue;
        }
        if (line[0] == '[' && line[line.size() - 1] == ']')
        {
            section = to_lower(trim(line.substr(1, line.size() - 2)));
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
        {
            continue;
        }
        _values[section + "/" + to_lower(trim(line.substr(0, eq)))] = trim(line.substr(eq + 1));
    }
    _loaded = true;
    return true;
}

std::string IniFile::get(const std::string& section, const std::string& key) const
{
    auto it = _values.find(to_lower(section) + "/" + to_lower(key));
    return it == _values.end() ? std::string() : it->second;
}

sys_string remote_config_path()
{
    std::string from_env;
    if (platform::get_environment_variable("MPP_REMOTE_CONFIG", from_env) && !from_env.empty())
    {
        return platform::utf8_to_sys(platform::ansi_to_utf8(from_env));
    }
    sys_string path = platform::module_path();
    const size_t slash = path.find_last_of(SYSTEXT("/\\"));
    path = slash == sys_string::npos ? sys_string() : path.substr(0, slash + 1);
    const std::string name = REMOTE_CONFIG_FILE_NAME;
    return path + sys_string(name.begin(), name.end()); // ASCII
}

std::string remote_token(const IniFile& ini)
{
    std::string token;
    if (platform::get_environment_variable("MPP_REMOTE_TOKEN", token) && !token.empty())
    {
        return token;
    }
    return ini.get("security", "token");
}

bool parse_host_port(const std::string& text_in, int default_port, HostPort& result)
{
    const std::string text = trim(text_in);
    result.port = default_port;
    if (text.empty())
    {
        return false;
    }
    std::string port_text;
    if (text[0] == '[')
    {
        const size_t close = text.find(']');
        if (close == std::string::npos)
        {
            return false;
        }
        result.host = text.substr(1, close - 1);
        if (close + 1 < text.size())
        {
            if (text[close + 1] != ':')
            {
                return false;
            }
            port_text = text.substr(close + 2);
        }
    }
    else
    {
        const size_t colon = text.find(':');
        if (colon != std::string::npos && text.find(':', colon + 1) == std::string::npos)
        {
            result.host = text.substr(0, colon);
            port_text = text.substr(colon + 1);
        }
        else
        {
            result.host = text; // no port, or an IPv6 address without one
        }
    }
    if (result.host.empty())
    {
        return false;
    }
    if (!port_text.empty())
    {
        char* end = nullptr;
        const long port = strtol(port_text.c_str(), &end, 10);
        if (!end || *end || port <= 0 || port > 65535)
        {
            return false;
        }
        result.port = (int)port;
    }
    return true;
}

bool resolve_remote_host(const IniFile& ini, const std::string& text, int default_port, HostPort& result, std::string& error_message)
{
    const std::string alias = ini.get("hosts", trim(text));
    const std::string value = alias.empty() ? trim(text) : alias;
    if (!parse_host_port(value, default_port, result))
    {
        error_message = "invalid host: " + value;
        return false;
    }
    return true;
}

bool parse_allow_list(const std::string& text, std::vector<AllowRule>& rules, std::string& error_message)
{
    std::stringstream ss(text);
    std::string item;
    while (std::getline(ss, item, ','))
    {
        item = trim(item);
        if (item.empty())
        {
            continue;
        }
        AllowRule rule;
        std::string address = item;
        const size_t slash = item.find('/');
        if (slash != std::string::npos)
        {
            address = item.substr(0, slash);
        }
        if (!platform::parse_numeric_address(address.c_str(), rule.address))
        {
            // the system may lack IPv6 (Windows XP): the IPv6 text is parsed here then
            if (address.find(':') == std::string::npos || !parse_ipv6_text(address, rule.address.bytes))
            {
                error_message = "invalid address in the allow list: " + item;
                return false;
            }
            rule.address.family = 6;
        }
        const int max_bits = rule.address.family == 4 ? 32 : 128;
        rule.prefix_bits = max_bits;
        if (slash != std::string::npos)
        {
            char* end = nullptr;
            const long bits = strtol(item.c_str() + slash + 1, &end, 10);
            if (!end || *end || bits < 0 || bits > max_bits)
            {
                error_message = "invalid prefix in the allow list: " + item;
                return false;
            }
            rule.prefix_bits = (int)bits;
        }
        rules.push_back(rule);
    }
    return true;
}

bool address_allowed(const std::vector<AllowRule>& rules, const platform::NetAddress& address)
{
    for (const AllowRule& rule : rules)
    {
        if (rule.address.family != address.family)
        {
            continue;
        }
        int bits = rule.prefix_bits;
        bool match = true;
        for (int i = 0; bits > 0 && match; i++, bits -= 8)
        {
            const uint8_t mask = bits >= 8 ? 0xFF : (uint8_t)(0xFF << (8 - bits));
            match = (rule.address.bytes[i] & mask) == (address.bytes[i] & mask);
        }
        if (match)
        {
            return true;
        }
    }
    return false;
}
