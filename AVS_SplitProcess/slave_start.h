#pragma once

// Starting a slave process: used by the master (MP_Pipeline, for its local slaves) and by the
// agent (the slave executable with --agent, for the slaves of remote masters).

#include "platform.h"
#include "SystemChar.h"

#include <functional>
#include <memory>

// Starts the slave executable with the script (passed in the environment, ANSI) and the script
// name variables (NULL: none), and waits for its handshake. Returns the slave's stdin (the slave
// runs while it is kept); null on failure, error_msg tells why (the slave's error message).
// on_input (optional) gets the slave's stdin as soon as the process runs, before the handshake
// (the slave's script may wait for a connection handed over to it), and null before it is
// closed on failure; on success the returned object is the same.
// One start at a time in the process (the environment is process wide).
std::unique_ptr<platform::ChildInput> start_slave_process(const sys_string& slave_exec, const char* script,
    const SYSCHAR* script_name_vars, platform::ChildProcessGroup& group, char* error_msg, size_t error_msg_len,
    const std::function<void(platform::ChildInput*)>& on_input = nullptr);
