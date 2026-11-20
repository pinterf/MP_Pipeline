#define MP_PIPELINE_IMPLEMENTATION

#include "common.h"
#include "MP_Pipeline.h"
#include "slave_common.h"
#include "statement.h"
#include "utils.h"
#include "trace.h"
#include "ScopeExit.h"

#include <regex>
#include <sstream>
#include <string>
#include <functional>
#include <algorithm>

#include "platform.h"
#include "SharedMemoryCommon.h"
#include "NetClient.h"
#include "NetProtocol.h"

#define BRANCH_STATEMENT_START "^\\s*### branch:"
#define BRANCH_STATEMENT_PARAM "\\s*(\\d+)(?:\\s*,\\s*(\\d{1,7}))?\\s*$"

#define PLATFORM_SCAN_FORMAT "%16s"
#define PLATFORM_PATTERN "^\\s*### platform:\\s*(\\w+)\\s*$"
#define PLATFORM_STATEMENT_START "^[ \\t]*### platform:"

#define PREFETCH_STATEMENT_START "^\\s*### prefetch:"
#define PREFETCH_STATEMENT_PARAM "\\s*(\\d+)\\s*,\\s*(\\d+)\\s*$"

#define EXPORT_CLIP_STATEMENT_START "^\\s*### export clip:"
#define PASS_CLIP_STATEMENT_START "^\\s*### pass clip:"
#define CLIP_LIST_STATEMENT_PARAM "\\s*((?:[_A-Za-z][_A-Za-z0-9]*\\s*(?:,\\s*|$))+)"

#define TAG_INHERIT_START "### inherit start ###"
#define TAG_INHERIT_END "### inherit end ###"

#define MT_MODE_START "^\\s*### setmtmode:"
#define MT_MODE_PARAM "\\s*(\\d+)\\s*,\\s*(\\d+)\\s*$"



#define FRAME_PROPS_STATEMENT_START "^\\s*### frame props:"
#define FRAME_PROPS_STATEMENT_PARAM "\\s*(\\w+)\\s*$"

#define REMOTE_STATEMENT_START "^\\s*### remote:"
#define REMOTE_STATEMENT_PARAM "\\s*(.*?)\\s*$"

#define AUDIO_STATEMENT_START "^\\s*### audio:"
#define AUDIO_STATEMENT_PARAM "\\s*(\\w+)\\s*$"

#define LOAD_PLUGIN_FUNCTION_NAME "MPP_Load"
#define GET_UPSTREAM_CLIP_FUNCTION_NAME "MPP_GetUpstreamClip"
#define PREPARE_DOWNSTREAM_CLIP_FUNCTION_NAME "MPP_PrepareDownstreamClip"
#define CLIENT_TEMPLATE "MPP_SharedMemoryClient(\"%s\", %d, \"None\", clip_index=clip_index)"

static const int DEFAULT_THUNK_SIZE = 1;


using namespace std;

AVSValue __cdecl Create_MP_Pipeline(AVSValue args, void* user_data, IScriptEnvironment* env)
{
    return new MP_Pipeline(MP_Pipeline_parameter_storage_t(args), env);
}

MP_Pipeline::MP_Pipeline(const MP_Pipeline_parameter_storage_t& o, IScriptEnvironment* env)
    : MP_Pipeline_parameter_storage_t(o),
    _all_tcp(false)
{
    memset(_instance_id, 0, sizeof(_instance_id));
    const std::string instance_id = platform::new_unique_id();
    if (instance_id.empty())
    {
        env->ThrowError("MP_Pipeline: Unable to create a unique instance id.");
    }
    strncpy(_instance_id, instance_id.c_str(), sizeof(_instance_id) - 1);

    // the system kills the slave processes when the master process ends unexpectedly
    try
    {
        _slaves.reset(new platform::ChildProcessGroup());
    } catch (const std::exception& e) {
        env->ThrowError("MP_Pipeline: Unable to create the slave process group: %s", e.what());
    }
    // MPP_TRANSPORT=tcp: the network transport between the local processes (a test of the
    // network code without a second machine, see notes/NETWORK_PLAN.md)
    std::string transport;
    if (platform::get_environment_variable("MPP_TRANSPORT", transport) && streqi(transport.c_str(), "tcp"))
    {
        _all_tcp = true;
        ensure_local_agent(env);
    }
    this->create_pipeline(env);
}

void MP_Pipeline::ensure_local_agent(IScriptEnvironment* env)
{
    if (_agent)
    {
        return;
    }
    _net_token = platform::new_unique_id();
    if (_net_token.empty())
    {
        env->ThrowError("MP_Pipeline: Unable to create a session token.");
    }
    try
    {
        _agent.reset(new NetLocalAgent(_net_token));
    } catch (const std::exception& e) {
        env->ThrowError("MP_Pipeline: %s", e.what());
    }
}

MP_Pipeline::~MP_Pipeline()
{
    // a normal end: the slaves clean up and terminate themselves, the master does not wait for
    // them (unless always_kill_children)
    stop_slaves(_always_kill_children);
    // POSIX: the names of what a killed slave could not remove (the running slaves have their
    // objects mapped, removing the names does not disturb them)
    platform::remove_named_objects(get_shared_memory_key_prefix(_instance_id));
}

void MP_Pipeline::stop_slaves(bool kill)
{
    // the agent uses the slaves' stdin: it stops first
    if (_agent)
    {
        _agent->stop();
    }
    // closing their stdin tells the slaves to exit
    _slave_inputs.clear();
    if (_slaves)
    {
        _slaves->set_kill_on_destroy(kill);
        _slaves.reset();
    }
    // remote slaves: a normal end lets them finish, otherwise the agents kill them
    for (auto& it : _remote_sessions)
    {
        it.second->end(!kill);
    }
    _remote_sessions.clear();
}

std::string MP_Pipeline::client_call(int port) const
{
    char call[512];
    auto target = _client_targets.find(port);
    if (target != _client_targets.end())
    {
        // a remote block: its agent hands the connection over to the block's server (also for a
        // client on another agent's machine: it connects to this one)
        snprintf(call, sizeof(call), "MPP_NetClient(\"%s\", %d, \"%s\", %d, \"%s\", \"%s\", clip_index=clip_index)",
            _instance_id, port, target->second.host.c_str(), target->second.agent_port,
            target->second.session.c_str(), target->second.token.c_str());
    } else if (_local_net_servers.count(port))
    {
        // a local block serving over TCP: the master's agent hands the connection over (a
        // client on an agent's machine gets the reverse call instead, see start_block_slave)
        snprintf(call, sizeof(call), "MPP_NetClient(\"%s\", %d, \"127.0.0.1\", %d, \"%s\", \"%s\", clip_index=clip_index)",
            _instance_id, port, _agent->port(), NET_LOCAL_SESSION_ID, _net_token.c_str());
    } else {
        snprintf(call, sizeof(call), CLIENT_TEMPLATE, _instance_id, port);
    }
    return call;
}

void MP_Pipeline::slave_started(int port, platform::ChildInput* input)
{
    if (_agent)
    {
        _agent->add_slave(port, input);
    }
}

void add_load_plugin_function(char* script, const char* platform, IScriptEnvironment* env)
{
    // the script is ANSI text (as the paths AviSynth gets from a script)
    const sys_string module_path = platform::module_path();
    if (module_path.empty())
    {
        env->ThrowError("MP_Pipeline: Unable to get the path of the plugin.");
    }
    const std::string self_path = platform::sys_to_ansi(module_path) + platform_file_suffix(platform);
    sprintf_append(script, "function %s() {\n LoadPlugin(\"%s\")\n }\n", LOAD_PLUGIN_FUNCTION_NAME, self_path.c_str());
}

bool process_clip_list_statement(const char* statement_start, const char* statement_full, const char* script, function<void (const char*)> callback)
{
    char* statement_param;
    if (!has_statement(script, statement_start))
    {
        return true;
    }
    if (!scan_statement(script, statement_full, NULL, 
        NULL, &statement_param,
        NULL, NULL))
    {
        return false;
    }
    const char* current_pos = statement_param;
    regex re("^\\s*([_A-Za-z0-9]+)\\s*(?:,|$)", regex::ECMAScript);
    cmatch m;
    while (*current_pos)
    {
        if (!regex_search(current_pos, m, re))
        {
            free(statement_param);
            return false;
        }
        callback(m[1].str().c_str());
        current_pos = m[0].second;
    }
    free(statement_param);
    return true;
}

bool process_export_clip_statement(const char* script, function<void (const char*)> callback)
{
    return process_clip_list_statement(EXPORT_CLIP_STATEMENT_START, EXPORT_CLIP_STATEMENT_START CLIP_LIST_STATEMENT_PARAM, script, callback);
}

void append_import_clip_signature(char* s, const char* clip_var_name)
{
    sprintf_append(s, "### imported clip: %s ###", clip_var_name);
}

void process_pass_clip_statement(char* script, char* next_script, IScriptEnvironment* env)
{
    bool result = process_clip_list_statement(PASS_CLIP_STATEMENT_START, PASS_CLIP_STATEMENT_START CLIP_LIST_STATEMENT_PARAM, script,
        [=] (const char* clip_var_name) {
            char* pattern = (char*)malloc(strlen(clip_var_name) + 256);
            strcpy(pattern, "^.*");
            append_import_clip_signature(pattern, clip_var_name);
            strcat(pattern, "$");
            regex re = make_line_regex(pattern, false);
            free(pattern);
            pattern = NULL;

            cmatch m;
            if (regex_search(script, m, re))
            {
                strcat(next_script, m[0].str().c_str());
                strcat(next_script, "\n");
            } else {
                env->ThrowError("MP_Pipeline: %s is not an imported clip.", clip_var_name);
            }
        }
    );    
    if (!result)
    {
        env->ThrowError("MP_Pipeline: Invalid pass clip statement.");
    }
}

// Script lines failing with a readable message when 'value' (a variable name or "last") is
// undefined or not a clip, instead of "Invalid arguments to function 'MPP_PrepareDownstreamClip'".
// try/catch, IsClip and Assert exist in AviSynth 2.6 too.
void append_clip_check(char* script, const char* value, const char* message)
{
    sprintf_append(script, "try { MPP_Checked = %s } catch (MPP_Error) { MPP_Checked = 0 }\n", value);
    sprintf_append(script, "Assert(IsClip(MPP_Checked), \"%s\")\n", message);
}

// prepares 'last' for the downstream process, last statement of a slave script part
void append_prepare_last(char* script, int block_number)
{
    char message[128];
    snprintf(message, sizeof(message), "MP_Pipeline: script block %d must end with a clip", block_number);
    append_clip_check(script, "last", message);
    sprintf_append(script, "MPP_Checked.%s()\n", PREPARE_DOWNSTREAM_CLIP_FUNCTION_NAME);
}

void prepare_export_clip(char* script, char* next_script, int process_id, int block_number, IScriptEnvironment* env)
{
    int i = 0;
    bool result = process_export_clip_statement(script, [=, &i] (const char* clip_var_name) {
        i++;
        char message[256];
        snprintf(message, sizeof(message), "MP_Pipeline: script block %d: exported variable '%s' is not a clip", block_number, clip_var_name);
        append_clip_check(script, clip_var_name, message);
        sprintf_append(script, "%s = MPP_Checked.%s()\n", clip_var_name, PREPARE_DOWNSTREAM_CLIP_FUNCTION_NAME);
        sprintf_append(next_script, "%s = %s_%d(%d) ", clip_var_name, GET_UPSTREAM_CLIP_FUNCTION_NAME, process_id, i);
        append_import_clip_signature(next_script, clip_var_name);
        strcat(next_script, "\n");
    });
    if (!result)
    {
        env->ThrowError("MP_Pipeline: Invalid export statement");
    }
    if (i > MAX_EXPORTED_CLIPS)
    {
        env->ThrowError("MP_Pipeline: script block %d exports %d clips, max. %d are allowed", block_number, i, MAX_EXPORTED_CLIPS);
    }
}

// more than one platform statement: only the first one would be used, silently
void check_single_platform(const char* script, int block_number, IScriptEnvironment* env)
{
    if (count_statements(script, PLATFORM_STATEMENT_START) > 1)
    {
        env->ThrowError("MP_Pipeline: script block %d has more than one ### platform statement", block_number);
    }
}

void MP_Pipeline::prepare_slave(slave_create_params* params, bool remote, bool net, IScriptEnvironment* env)
{
    params->slave_group = _slaves.get();
    scan_statement(params->script, PLATFORM_PATTERN, NULL, PLATFORM_SCAN_FORMAT, params->slave_platform);
    // a remote block: the agent decides (its machine may have the other bitness pair)
    if (!remote && !platform::supports_other_platforms())
    {
        // ignored (a native slave), so that scripts written for Windows run unchanged
        params->slave_platform[0] = 0;
    }

    sprintf_append(params->script, "%s(\"%s\", %s()", (net || remote) ? "MPP_NetServer" : "MPP_SharedMemoryServer",
        _instance_id, GET_OUTPUT_PORT_FUNCTION_NAME);

    auto export_callback = [params] (const char* clip_var_name) {
        sprintf_append(params->script, ", %s", clip_var_name);
    };

    if (!process_export_clip_statement(params->script, export_callback))
    {
        env->ThrowError("MP_Pipeline: Unexpected error: process_export_clip_statement in prepare_slave failed.");
    }

    if (has_statement(params->script, PREFETCH_STATEMENT_START))
    {
        int max_cache_frames, cache_behind;
        if (!scan_statement(params->script, PREFETCH_STATEMENT_START PREFETCH_STATEMENT_PARAM, NULL, 
            "%d", &max_cache_frames,
            "%d", &cache_behind,
            NULL, NULL))
        {
            env->ThrowError("MP_Pipeline: Invalid cache statement.");
        }
        sprintf_append(params->script, ", max_cache_frames=%d, cache_behind=%d", max_cache_frames, cache_behind);
    }
    // "### lock threads to cores" is accepted and ignored since 2.0: the operating system schedules
    // the threads (pinning them did not help with today's schedulers, hybrid and many-core CPUs)
    if (has_statement(params->script, FRAME_PROPS_STATEMENT_START))
    {
        char value[8] = { 0 };
        if (!scan_statement(params->script, FRAME_PROPS_STATEMENT_START FRAME_PROPS_STATEMENT_PARAM, NULL,
            "%7s", value,
            NULL, NULL) ||
            (!streqi(value, "on") && !streqi(value, "off")))
        {
            env->ThrowError("MP_Pipeline: Invalid frame props statement, use \"### frame props: on\" or \"### frame props: off\".");
        }
        if (streqi(value, "off"))
        {
            strcat(params->script, ", props=false");
        }
    }
    if (has_statement(params->script, AUDIO_STATEMENT_START))
    {
        char value[8] = { 0 };
        if (!scan_statement(params->script, AUDIO_STATEMENT_START AUDIO_STATEMENT_PARAM, NULL,
            "%7s", value,
            NULL, NULL) ||
            (!streqi(value, "on") && !streqi(value, "off")))
        {
            env->ThrowError("MP_Pipeline: Invalid audio statement, use \"### audio: on\" or \"### audio: off\".");
        }
        if (streqi(value, "off"))
        {
            strcat(params->script, ", audio=false");
        }
    }
    strcat(params->script, ")\n");

    if (!remote)
    {
        // a remote block: the agent adds it with the plugin path of its machine
        add_load_plugin_function(params->script, params->slave_platform, env);
    }
}

void MP_Pipeline::scan_remote_blocks(IScriptEnvironment* env)
{
    // the blocks as create_pipeline splits them, on a copy
    std::vector<char> copy(_script, _script + strlen(_script) + 1);
    char* pos = copy.data();
    _remote_blocks.assign(1, false);
    while (true)
    {
        char* splitter_pos = NULL;
        char* splitter_line = NULL;
        if (!scan_statement(pos, SCRIPT_SPLITTER_PATTERN, &splitter_pos, NULL, &splitter_line))
        {
            break;
        }
        const size_t splitter_length = strlen(splitter_line);
        free(splitter_line);
        const char saved = *splitter_pos;
        *splitter_pos = 0;
        _remote_blocks.push_back(has_statement(pos, REMOTE_STATEMENT_START));
        *splitter_pos = saved;
        pos = splitter_pos + splitter_length;
    }
    if (has_statement(pos, REMOTE_STATEMENT_START))
    {
        env->ThrowError("MP_Pipeline: ### remote: the last script block runs in this process (the host application), it can't be remote");
    }
}

bool MP_Pipeline::block_serves_network(int block_number, const char* script) const
{
    if (_all_tcp)
    {
        return true;
    }
    // the next block reads the clips; the exported ones may be passed on to any later block
    const int next = block_number + 1;
    if (next < (int)_remote_blocks.size() && _remote_blocks[next])
    {
        return true;
    }
    if (has_statement(script, EXPORT_CLIP_STATEMENT_START))
    {
        for (int i = next + 1; i < (int)_remote_blocks.size(); i++)
        {
            if (_remote_blocks[i])
            {
                return true;
            }
        }
    }
    return false;
}

std::vector<NetRemoteSession*> MP_Pipeline::remote_sessions_for_block(const char* script, int block_number, IScriptEnvironment* env)
{
    std::vector<NetRemoteSession*> result;
    if (!has_statement(script, REMOTE_STATEMENT_START))
    {
        return result;
    }
    if (count_statements(script, REMOTE_STATEMENT_START) > 1)
    {
        env->ThrowError("MP_Pipeline: script block %d has more than one ### remote statement", block_number);
    }
    const char* value = NULL;
    if (!scan_statement(script, REMOTE_STATEMENT_START REMOTE_STATEMENT_PARAM, NULL, NULL, &value, NULL, NULL) || !value)
    {
        env->ThrowError("MP_Pipeline: script block %d: invalid ### remote statement, use \"### remote: host[:port]\"", block_number);
    }
    const std::string text = value;
    free((void*)value);
    std::vector<std::string> hosts;
    size_t start = 0;
    while (true)
    {
        const size_t comma = text.find(',', start);
        std::string host = text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        const size_t first = host.find_first_not_of(" \t");
        const size_t last = host.find_last_not_of(" \t");
        host = first == std::string::npos ? std::string() : host.substr(first, last - first + 1);
        if (host.empty())
        {
            env->ThrowError("MP_Pipeline: script block %d: invalid ### remote statement, use \"### remote: host[:port][, host[:port]...]\"", block_number);
        }
        hosts.push_back(host);
        if (comma == std::string::npos)
        {
            break;
        }
        start = comma + 1;
    }
    if (hosts.size() > 1 && !has_statement(script, BRANCH_STATEMENT_START))
    {
        env->ThrowError("MP_Pipeline: script block %d: several ### remote hosts need ### branch (the branch processes run on them in turn)", block_number);
    }
    std::string error;
    if (!_remote_config)
    {
        _remote_config.reset(new IniFile());
        if (!_remote_config->load(remote_config_path(), error))
        {
            env->ThrowError("MP_Pipeline: %s", error.c_str());
        }
    }
    for (const std::string& host : hosts)
    {
        HostPort target;
        if (!resolve_remote_host(*_remote_config, host, NET_DEFAULT_AGENT_PORT, target, error))
        {
            env->ThrowError("MP_Pipeline: script block %d: ### remote: %s", block_number, error.c_str());
        }
        const std::string key = target.host + ":" + std::to_string(target.port);
        auto it = _remote_sessions.find(key);
        if (it != _remote_sessions.end())
        {
            result.push_back(it->second.get());
            continue;
        }
        try
        {
            std::unique_ptr<NetRemoteSession> session(new NetRemoteSession(target.host, target.port, remote_token(*_remote_config)));
            result.push_back(session.get());
            _remote_sessions[key] = std::move(session);
        } catch (const std::exception& e) {
            env->ThrowError("MP_Pipeline: script block %d: remote %s: %s", block_number, key.c_str(), e.what());
        }
    }
    return result;
}

static void replace_all(std::string& s, const std::string& from, const std::string& to)
{
    for (size_t pos = s.find(from); pos != std::string::npos; pos = s.find(from, pos + to.size()))
    {
        s.replace(pos, from.size(), to);
    }
}

void MP_Pipeline::start_block_slave(slave_create_params* params, NetRemoteSession* remote, bool net, int* port, IScriptEnvironment* env)
{
    if (!remote)
    {
        if (net)
        {
            ensure_local_agent(env);
        }
        std::unique_ptr<platform::ChildInput> slave_input;
        create_slave(env, params, port, slave_input);
        slave_started(*port, slave_input.get());
        _slave_inputs.push_back(std::move(slave_input));
        if (net)
        {
            _local_net_servers.insert(*port);
        }
        return;
    }
    std::string script, script_name_vars, error;
    prepare_remote_slave(env, params, port, script, script_name_vars);
    // The clients of local blocks serving over TCP: the master never listens, so it opens their
    // connections to the agent itself (reverse) and hands its end over to the local server; the
    // agent hands the other end over to the remote slave as soon as it runs. One connection per
    // server for the slave, its clients share it. (Unused ones, e.g. an inherited function of a
    // block the slave does not read, just wait idle.)
    for (int server : _local_net_servers)
    {
        const std::string local_call = client_call(server);
        if (script.find(local_call) == std::string::npos)
        {
            continue;
        }
        char reverse_call[256];
        snprintf(reverse_call, sizeof(reverse_call), "MPP_NetClient(\"%s\", %d, \"\", 0, \"%s\", \"\", clip_index=clip_index)",
            _instance_id, server, NET_REVERSE_SESSION_ID);
        replace_all(script, local_call, reverse_call);
        std::unique_ptr<platform::Socket> connection = remote->open_reverse(*port, server, error);
        if (!connection || !_agent->hand_over(server, *connection, error))
        {
            env->ThrowError("%s: Unable to connect block server %d to %s: %s", params->filter_name, server, remote->host().c_str(), error.c_str());
        }
    }
    if (!remote->start_slave(*port, params->slave_platform, script, script_name_vars, error))
    {
        // error is the agent's or the slave's output, never a format string
        env->ThrowError("%s: Unable to create slave process on %s. Message: %s", params->filter_name, remote->host().c_str(), error.c_str());
    }
    ClientTarget target;
    target.host = remote->host();
    target.agent_port = remote->port();
    target.session = remote->session_id();
    target.token = remote->session_token();
    _client_targets[*port] = target;
}

void copy_inherit_block(const char* source, char* target)
{
    std::regex start_pattern("\\s*" + std::string(TAG_INHERIT_START) + "\\s*");
    std::regex end_pattern("\\s*" + std::string(TAG_INHERIT_END) + "\\s*");

    std::stringstream section;
    std::string line;

    std::stringstream in(source);
    bool inside = false;
    while (std::getline(in, line, '\n')) {
      if (inside) {
        section << line << std::endl;
        if (std::regex_match(line, end_pattern))
        {
          strcat(target, section.str().c_str());
          section = std::stringstream(); // reset stream
          inside = false;
        }
      }
      else {
        if (std::regex_match(line, start_pattern))
        {
          section << line << std::endl;
          inside = true;
        }
      }
    } 
/*
  // old regex version kept for reference: 
  // When character count between sections is exceeding some hundred characters, it becomes too complex
  // and results in exception "error_stack", e.g. stack is limited to e.g. 600 steps
  /6 diring regex evaluation

  char pattern[256];
  sprintf(pattern, "^\\s*%s\\s*$(?:.|\\s)*?^\\s*%s\\s*$", TAG_INHERIT_START, TAG_INHERIT_END);
  // ^\s*### inherit start ###\s*$(?:.|\s)*?^\s*### inherit end ###\s*$
  regex re(pattern, regex::ECMAScript);
  cmatch m;

  try {
    // copy (optionally multiple) inherit start-end sections
    while (regex_search(source, m, re))
    {
      strncat(target, m[0].first, m[0].length()); // first start section-end section, inclusive start-end tags
      strcat(target, "\n");
      source = m[0].second; // pointer to after the first end section
    }
  }
  catch (const std::regex_error& e)
  {
    if (e.code() == std::regex_constants::error_complexity)
      throw AvisynthError("MP_Pipeline: error in regex parsing 'inherit block': The complexity of an attempted match against a regular expression exceeded a pre-set level.");
    else if (e.code() == std::regex_constants::error_stack)
      throw AvisynthError("MP_Pipeline: error in regex parsing 'inherit block': There was insufficient memory to determine whether the regular expression could match the specified character sequence.");
    std::string err = "MP_Pipeline: Error in regex library while copying 'inherit block':\n" + std::string(e.what())
      + "\nCode:" + std::string(std::to_string(e.code()));
    throw AvisynthError(err.c_str());
  }
*/
    // Ensure last is a clip even after LoadPlugin() calls
    strcat(target, "\nlast\n");
}

void begin_get_upstream_clip_function(char* script, int process_id)
{
    sprintf_append(script, "%s\nfunction %s_%d(int clip_index) {\n", TAG_INHERIT_START, GET_UPSTREAM_CLIP_FUNCTION_NAME, process_id);
}

void end_get_upstream_clip_function(char* script)
{
    sprintf_append(script, "}\n%s\n", TAG_INHERIT_END);
}

void begin_prepare_downstream_clip_function(char* script)
{
    sprintf_append(script, "function %s(clip c) {\n", PREPARE_DOWNSTREAM_CLIP_FUNCTION_NAME);
}

void end_prepare_downstream_clip_function(char* script)
{
    strcat(script, "}\n");
}

void MP_Pipeline::create_branch(char* script, char* next_script, int* slave_count, int block_number,
    const std::vector<NetRemoteSession*>& remote, bool net, IScriptEnvironment* env)
{
    int branch_count = 0;
    char* thunk_size_str = NULL;
    char* branch_line_ptr = NULL;
    int thunk_size = DEFAULT_THUNK_SIZE;

    if (!scan_statement(script, BRANCH_STATEMENT_START BRANCH_STATEMENT_PARAM, &branch_line_ptr, "%d", &branch_count, NULL, &thunk_size_str, NULL, NULL))
    {
        env->ThrowError("MP_Pipeline: Invalid branch statement.");
    }
    if (thunk_size_str && strlen(thunk_size_str) > 0)
    {
        sscanf(thunk_size_str, "%d", &thunk_size);
    }
    // free(thunk_size_str);
    if (branch_count < 2 || branch_count >= MAX_SLAVES)
    {
        env->ThrowError("MP_Pipeline: Invalid branch count: %d", branch_count);
    }
    if (thunk_size <= 0)
    {
        env->ThrowError("MP_Pipeline: Invalid thunk size: %d", thunk_size);
    }
    *branch_line_ptr = 0;
    size_t buffer_size = strlen(script) + 1024;
    int process_id = *slave_count;
    char* buffer = (char*)malloc(buffer_size);
    auto cleanup = make_scope_exit([&] { free(buffer); });
    {
        memset(buffer, 0, buffer_size);

        const char* GET_BRANCH_ID = "MPP_GetBranchID";
        snprintf(buffer, buffer_size, "global MP_PIPELINE_BRANCH_ID = %s()\n%s\n", GET_BRANCH_ID, script);
        append_prepare_last(buffer, block_number);
        prepare_export_clip(buffer, next_script, process_id, block_number, env);
        sprintf_append(buffer, "%s\n", branch_line_ptr + 1);

        char* script_end = buffer + strlen(buffer);

        begin_get_upstream_clip_function(next_script, process_id);
        sprintf_append(next_script, "return ThunkedInterleave(%d,", thunk_size);

        for (int i = 0; i < branch_count; i++)
        {
            if ((*slave_count) >= MAX_SLAVES)
            {
                env->ThrowError("MP_Pipeline: Too many slaves.");
            }
            *script_end = 0;

            sprintf_append(buffer, "function %s() {\n return %d \n}\n", GET_BRANCH_ID, i);

            begin_prepare_downstream_clip_function(buffer);
            sprintf_append(buffer, "return c.SelectThunkEvery(%d, %d, %d)\n", thunk_size, branch_count, i);
            end_prepare_downstream_clip_function(buffer);
            
            slave_create_params params;

            memset(&params, 0, sizeof(params));
            params.filter_name = "MP_Pipeline";
            params.script = buffer;
            // several hosts: the branch processes run on them in turn
            NetRemoteSession* session = remote.empty() ? nullptr : remote[i % remote.size()];
            prepare_slave(&params, session != nullptr, net, env);

            int port = -1;
            start_block_slave(&params, session, net, &port, env);

            sprintf_append(next_script, "%s%s", i == 0 ? "" : ", ", client_call(port).c_str());

            (*slave_count)++;
        }
        strcat(next_script, ")\n");
        end_get_upstream_clip_function(next_script);
    }
}

// workaround for C2712
void MP_Pipeline::create_pipeline_finish(char* script, IScriptEnvironment* env)
{
    try
    {
        AVSValue value = env->Invoke("Eval", script);
        if (!value.IsClip())
        {
            throw AvisynthError("Not a clip.");
        }
        SetChild(value.AsClip());
    }
    catch (AvisynthError& e)
    {
        env->ThrowError("MP_Pipeline: Error while creating last part of the filter chain:\n%s", e.msg);
    }
}

void MP_Pipeline::create_pipeline(IScriptEnvironment* env)
{
    // a copy of the script, split into its blocks in place
    std::vector<char> script_copy(_script, _script + strlen(_script) + 1);
    char* script_dup = script_copy.data();
    char* buffer_store = NULL;
    char* current_script_part = NULL;
    char* next_script_part = NULL;
    int branch_ports[MAX_SLAVES + 1];
    memset(branch_ports, 0, sizeof(branch_ports));
    bool completed = false;


    scan_remote_blocks(env);

    auto cleanup = make_scope_exit([&]
    {
        if (!completed) {
            // Some error happened, terminate all slave processes
            stop_slaves(true);
            platform::remove_named_objects(get_shared_memory_key_prefix(_instance_id));
        }
        free(buffer_store);
    });
    {
        size_t buffer_size = strlen(_script) + 256000;
        buffer_store = (char*)malloc(buffer_size * 2);
        memset(buffer_store, 0, buffer_size * 2);
        current_script_part = buffer_store;
        next_script_part = buffer_store + buffer_size;
        char* current_pos = script_dup;
        int slave_count = 0;
        int block_number = 0; // 1-based, as the user sees the blocks (a branch is one block)
        int port = 0;

        sprintf(current_script_part, "%s()\n", LOAD_PLUGIN_FUNCTION_NAME);
        while (true)
        {
            sprintf(next_script_part, "%s()\n", LOAD_PLUGIN_FUNCTION_NAME);

            int process_id = slave_count;
            block_number++;
            sprintf_append(next_script_part, "%s_%d(0)\n", GET_UPSTREAM_CLIP_FUNCTION_NAME, process_id);

            char* splitter_pos = NULL;
            char* splitter_line = NULL;
            if (!scan_statement(current_pos, SCRIPT_SPLITTER_PATTERN, &splitter_pos, NULL, &splitter_line))
            {
                break;
            }
            // there may be spaces in the splitter line, so we must get its length in runtime
            size_t splitter_length = strlen(splitter_line);
            free(splitter_line);
            splitter_line = NULL;
            if (slave_count >= MAX_SLAVES)
            {
                env->ThrowError("MP_Pipeline: Too many slaves");
            }
            // terminate current script part
            memset(splitter_pos, 0, splitter_length);

            strcat(current_script_part, current_pos);
            copy_inherit_block(current_script_part, next_script_part);

            process_pass_clip_statement(current_script_part, next_script_part, env);
            check_single_platform(current_script_part, block_number, env);

            const std::vector<NetRemoteSession*> remote = remote_sessions_for_block(current_script_part, block_number, env);
            const bool net = remote.empty() && block_serves_network(block_number, current_script_part);
            if (has_statement(current_script_part, BRANCH_STATEMENT_START))
            {
                create_branch(current_script_part, next_script_part, &slave_count, block_number, remote, net, env);
                port = 0;
            } else {
                append_prepare_last(current_script_part, block_number);
                prepare_export_clip(current_script_part, next_script_part, process_id, block_number, env);

                begin_prepare_downstream_clip_function(current_script_part);
                strcat(current_script_part, "return c\n");
                end_prepare_downstream_clip_function(current_script_part);

                slave_create_params params;
                memset(&params, 0, sizeof(params));
                params.filter_name = "MP_Pipeline";
                params.script = current_script_part;
                NetRemoteSession* session = remote.empty() ? nullptr : remote[0];
                prepare_slave(&params, session != nullptr, net, env);

                start_block_slave(&params, session, net, &port, env);
				
			int mt_mode, mt_threads;
			bool mt_mode_b = false;
			if (has_statement(current_script_part, MT_MODE_START))
			{
				if (!scan_statement(current_script_part, MT_MODE_START MT_MODE_PARAM, NULL, 
					"%d", &mt_mode,
					"%d", &mt_threads,
					NULL, NULL))
				{
					env->ThrowError("MP_Pipeline: Invalid SetMTMode statement.");
				} else {
					mt_mode_b = true;
				}
			}

                begin_get_upstream_clip_function(next_script_part, process_id);
				if (mt_mode_b)
				{
					sprintf_append(next_script_part, "SetMTMode(%d,%d)\nreturn %s\n", mt_mode, mt_threads, client_call(port).c_str());
				} else {
                sprintf_append(next_script_part, "return %s\n", client_call(port).c_str());
				}
                end_get_upstream_clip_function(next_script_part);
            }
            current_pos = splitter_pos + splitter_length;

            char* swap_tmp = current_script_part;
            current_script_part = next_script_part;
            next_script_part = swap_tmp;

            slave_count++;
        }
        if (slave_count == 0)
        {
            env->ThrowError("MP_Pipeline: Can't find any splitter.");
        }
        strcat(current_script_part, current_pos);
        sprintf_append(current_script_part, "function %s() {}\n", LOAD_PLUGIN_FUNCTION_NAME);
        create_pipeline_finish(current_script_part, env);
        completed = true;
    }
}