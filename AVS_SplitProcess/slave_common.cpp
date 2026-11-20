#include "common.h"

#include <stdio.h>
#include <string.h>
#include <string>
#include <atomic>
#include <mutex>

#include "slave_common.h"
#include "slave_start.h"
#include "ScopeExit.h"

#include "splitprocess.h"

#define TRACE_COMPONENT "slave_common"
#include "trace.h"

static std::atomic<int> _port_counter(1);

int get_unused_port()
{
    return ++_port_counter;
}

// Starts the slave and waits for its handshake. Returns the slave's stdin (the slave runs while it is
// kept), null on failure with the reason in error_msg.
static std::unique_ptr<platform::ChildInput> create_slave_process(slave_create_params* params, char* error_msg, size_t error_msg_len)
{
    memset(error_msg, 0, error_msg_len);
    auto fail = [&](const char* message) {
        TRACE("%s", message);
        snprintf(error_msg, error_msg_len, "%s", message);
        return std::unique_ptr<platform::ChildInput>();
    };

    sys_string slave_exec = platform::module_path();
    if (slave_exec.empty())
    {
        return fail("Unable to get path of slave executable.");
    }
    const std::string suffix = platform_file_suffix(params->slave_platform) + platform::slave_executable_suffix();
    slave_exec += sys_string(suffix.begin(), suffix.end()); // ASCII
    if (!platform::file_exists(slave_exec))
    {
        return fail("Can't find slave executable.");
    }

    return start_slave_process(slave_exec, params->script, params->script_name_vars, *params->slave_group,
        error_msg, error_msg_len);
}
static bool get_string_var(IScriptEnvironment* env, const std::string& name, const char** value)
{
    try
    {
        AVSValue v = env->GetVar(name.c_str());
        if (v.IsString())
        {
            *value = v.AsString();
            return true;
        }
    }
    catch (IScriptEnvironment::NotFound) {}
    return false;
}

// Collects the script name variables of the current script (the one that called MP_Pipeline),
// see SCRIPT_NAME_VARS, as UTF-8 "Name=value\n" lines. Empty when none is set (e.g. no Import
// in the master).
static std::string collect_script_name_vars(IScriptEnvironment* env)
{
    std::string result;
    for (const char* name : SCRIPT_NAME_VARS)
    {
        const char* value = NULL;
        std::string value_utf8;
        if (get_string_var(env, std::string("$") + name + "Utf8$", &value))
        {
            value_utf8 = value;
        }
        else if (get_string_var(env, std::string("$") + name + "$", &value))
        {
            // AviSynth 2.6 or older AviSynth+: ANSI only
            value_utf8 = platform::ansi_to_utf8(value);
        }
        if (!value_utf8.empty())
        {
            result += std::string(name) + "=" + value_utf8 + "\n";
        }
    }
    return result;
}

void create_slave(IScriptEnvironment* env, slave_create_params* params, int* new_slave_port, std::unique_ptr<platform::ChildInput>& slave_input)
{
    *new_slave_port = 0;
    slave_input.reset();

    size_t new_script_size = strlen(params->script) + 4096;
    char* new_script = new char[new_script_size];
    auto cleanup = make_scope_exit([&] { delete[] new_script; });
    // the environment variable content, empty when there is nothing to pass
    const sys_string script_name_vars = platform::utf8_to_sys(collect_script_name_vars(env));
    {
        memset(new_script, 0, new_script_size);

        strcat(new_script, params->script);
        strcat(new_script, "\n");
        int port = get_unused_port();
        if (port <= 0)
        {
            env->ThrowError("%s: Unable to get unused port, code: %d", params->filter_name, port);
        }
        sprintf_append(new_script, "function %s() {\n return %d \n}\n", GET_OUTPUT_PORT_FUNCTION_NAME, port);

        char error_msg[4096];
        memset(error_msg, 0, sizeof(error_msg));

        slave_create_params new_params;
        memcpy(&new_params, params, sizeof(new_params));
        new_params.script = new_script;
        new_params.script_name_vars = script_name_vars.empty() ? NULL : script_name_vars.c_str();

        TRACE("Creating slave, script: %s", new_script);

        slave_input = create_slave_process(&new_params, error_msg, sizeof(error_msg));
        if (!slave_input)
        {
            // error_msg is the slave's output, never use it as a format string
            env->ThrowError("%s: Unable to create slave process. Message: %s", params->filter_name, error_msg);
        }

        *new_slave_port = port;
    }
}

void prepare_remote_slave(IScriptEnvironment* env, slave_create_params* params, int* new_slave_port,
    std::string& script, std::string& script_name_vars)
{
    const int port = get_unused_port();
    script = std::string(params->script) + "\n";
    char port_function[256];
    snprintf(port_function, sizeof(port_function), "function %s() {\n return %d \n}\n", GET_OUTPUT_PORT_FUNCTION_NAME, port);
    script += port_function;
    script_name_vars = collect_script_name_vars(env);
    *new_slave_port = port;
}