#include "common.h"
#include "slave_start.h"
#include "splitprocess.h"

#include <mutex>
#include <string>

#define TRACE_COMPONENT "slave_start"
#include "trace.h"

// one slave start at a time in the process: the environment variables passed to the slave
// and the inherited pipe handles are process wide
static std::mutex& startup_mutex()
{
    static std::mutex lock;
    return lock;
}

std::unique_ptr<platform::ChildInput> start_slave_process(const sys_string& slave_exec, const char* script,
    const SYSCHAR* script_name_vars, platform::ChildProcessGroup& group, char* error_msg, size_t error_msg_len,
    const std::function<void(platform::ChildInput*)>& on_input)
{
    memset(error_msg, 0, error_msg_len);
    auto fail = [&](const char* message) {
        TRACE("%s", message);
        snprintf(error_msg, error_msg_len, "%s", message);
        return std::unique_ptr<platform::ChildInput>();
    };

    // the environment variables and the inherited pipe handles are process wide
    std::lock_guard<std::mutex> startup_lock(startup_mutex());
    if (!platform::set_environment_variable(SCRIPT_VAR_NAME_A, script))
    {
        return fail("Unable to pass the script to the slave process (environment).");
    }
    // NULL value removes the variable (failure is fine when it did not exist)
    platform::set_environment_variable(SCRIPT_NAME_VARS_VAR_NAME, script_name_vars);

    // closes our handles of the process and its output when leaving; the stdin is handed over
    // only on success, otherwise it is closed too and the slave sees the end of its input
    platform::ChildProcess slave;
    std::string start_error;
    if (!slave.start(slave_exec, group, start_error))
    {
        return fail(start_error.c_str());
    }
    std::unique_ptr<platform::ChildInput> input = slave.take_input();
    if (on_input)
    {
        on_input(input.get());
    }

    // Handshake: the slave prints SLAVE_OK_FLAG when its script is ready, or an error message
    // and exits. Other output may come first (e.g. a source filter printing its indexing progress
    // to stdout), so read until the flag shows up or the pipe is closed (slave exited).
    // A long output is kept in a sliding window: the latest output, where an error message is.
    bool success = false;
    const size_t SLAVE_OK_FLAG_LEN = strlen(SLAVE_OK_FLAG);
    const size_t capacity = error_msg_len - 1;
    size_t bytes_read = 0;
    while (true)
    {
        if (bytes_read >= capacity)
        {
            // keep the last 3/4 (a half received flag included), drop the oldest output
            const size_t keep = capacity * 3 / 4;
            memmove(error_msg, error_msg + bytes_read - keep, keep);
            memset(error_msg + keep, 0, error_msg_len - keep);
            bytes_read = keep;
        }
        const size_t cur_bytes_read = slave.read_output(error_msg + bytes_read, capacity - bytes_read);
        if (cur_bytes_read == 0)
        {
            break; // pipe closed
        }
        bytes_read += cur_bytes_read;
        if (bytes_read >= SLAVE_OK_FLAG_LEN && strstr(error_msg, SLAVE_OK_FLAG) != nullptr)
        {
            success = true;
            break;
        }
    }
    if (success)
    {
        return input;
    }
    if (on_input)
    {
        on_input(nullptr);
    }
    input.reset();

    // The slave reports its script error as the last thing it prints; drop preceding noise
    const char* last_error = nullptr;
    for (const char* p = strstr(error_msg, "Script error: "); p; p = strstr(p + 1, "Script error: "))
    {
        last_error = p;
    }
    if (last_error && last_error != error_msg)
    {
        memmove(error_msg, last_error, strlen(last_error) + 1);
    }
    size_t len = strlen(error_msg);
    while (len > 0 && (error_msg[len - 1] == '\r' || error_msg[len - 1] == '\n' || error_msg[len - 1] == ' '))
    {
        error_msg[--len] = 0;
    }
    if (len == 0)
    {
        // nothing printed: crashed or killed, the exit code is all we have
        uint32_t exit_code = 0;
        if (slave.wait_for_exit(5000, exit_code))
        {
            snprintf(error_msg, capacity, "The slave process exited without a message, exit code 0x%08lX.", (unsigned long)exit_code);
        }
        else
        {
            snprintf(error_msg, capacity, "The slave process closed its output without a message.");
        }
    }
    return std::unique_ptr<platform::ChildInput>();
}
