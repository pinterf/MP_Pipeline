#pragma once

// The operating system services MP_Pipeline uses, behind a portable interface.
// Implementations: platform_win32.cpp + platform_win32_slave.cpp (Windows XP and later),
// platform_posix.cpp + platform_posix_slave.cpp (Linux). No system header here: the rest of the
// code calls only these. See LINUX_PORT_PLAN.md.


#include <stdint.h>
#include <stdio.h>
#include <memory>
#include <string>

#include "NonCopyableClassBase.h"
#include "SystemChar.h"

namespace platform {

// timeout value: wait without a time limit
static const unsigned WAIT_INFINITE = 0xFFFFFFFF;

// --- processes and threads ---------------------------------------------------------------------

uint32_t current_process_id();
uint32_t current_thread_id();

// false when the process has exited, does not exist, or can't be queried
bool is_process_alive(uint32_t process_id);

// --- processors --------------------------------------------------------------------------------

// number of logical processors of the system (at least 1)
int processor_count();


// --- misc --------------------------------------------------------------------------------------

// a new unique id (a UUID as text), for the names of the kernel objects of an instance;
// empty on failure
std::string new_unique_id();

// a line for the debugger / DebugView (OutputDebugString on Windows)
void debug_output(const char* text);

// --- text --------------------------------------------------------------------------------------

// "ANSI" is the code page AviSynth uses for script text and file names on Windows
// (AreFileApisANSI() ? CP_ACP : CP_OEMCP); characters it does not have become '?'.
// Elsewhere everything is UTF-8 and the ANSI conversions return their input.
// sys_string (SystemChar.h) is UTF-16 on Windows and UTF-8 elsewhere.
std::string ansi_to_utf8(const std::string& s);
std::string utf8_to_ansi(const std::string& s);
sys_string utf8_to_sys(const std::string& s);
std::string sys_to_utf8(const sys_string& s);
std::string sys_to_ansi(const sys_string& s);

// --- files, modules, environment ---------------------------------------------------------------

// full path of the module (the plugin DLL or the executable) containing this code; empty on failure
sys_string module_path();

bool file_exists(const sys_string& path);

// Reads a variable of this process' environment; false when it is not set. The narrow version
// uses the process' ANSI code page (Windows), the wide one is exact.
bool get_environment_variable(const char* name, std::string& value);
#ifdef _WIN32
bool get_environment_variable(const SYSCHAR* name, sys_string& value);
#endif

// Sets a variable in the environment of this process (value NULL: removes it); the child
// processes started afterwards inherit it. The narrow version uses the process' ANSI code page
// (Windows), the wide one is exact.
bool set_environment_variable(const char* name, const char* value);
#ifdef _WIN32
// elsewhere SYSCHAR is char: the narrow version above
bool set_environment_variable(const SYSCHAR* name, const SYSCHAR* value);
#endif

// the end of the slave executable's file name, after the plugin's: ".slave.exe" / ".slave"
const char* slave_executable_suffix();

// the AviSynth library a slave loads when its block has no "### dll:" statement
const char* default_avisynth_library();

// "### platform:" (a slave of the other bitness) is available: Windows x86 / x64 only, elsewhere
// (Windows on ARM64, Linux) it is ignored
bool supports_other_platforms();

// --- child processes (the slaves) --------------------------------------------------------------

// The slave processes of one MP_Pipeline instance. When the master process ends unexpectedly
// (crash, killed), the processes of the group are killed (Windows: a job object with
// kill-on-close). At a normal end they may finish on their own: set_kill_on_destroy(false).
class ChildProcessGroup : private NonCopyableClassBase
{
public:
    // throws std::runtime_error
    ChildProcessGroup();
    // kills the processes of the group, unless set_kill_on_destroy(false) was called
    ~ChildProcessGroup();

    void set_kill_on_destroy(bool kill);

private:
    friend class ChildProcess;
    void* _job;
    bool _kill_on_destroy;
};

class Socket;

// The write end of a child's stdin. The slave runs while it is open; closing it (destroying
// this object) tells the slave to exit. It also carries messages to the slave: sockets handed
// over to it (the network transport). Windows: a pipe, POSIX: a Unix socket pair.
class ChildInput : private NonCopyableClassBase
{
public:
    ~ChildInput();

    // Hands the socket over to the child (it gets its own copy, ours may be closed afterwards).
    // stream 0: a client's connection for the child's server; otherwise a connection for the
    // child's client of that stream (the upstream block's server id), opened by that server.
    // Windows: WSADuplicateSocket and the protocol info through the pipe; POSIX: SCM_RIGHTS.
    // Not thread safe: one sender at a time. false: error_message tells why.
    bool send_socket(Socket& socket, std::string& error_message, uint32_t stream = 0);

private:
    friend class ChildProcess;
    ChildInput(void* handle, uint32_t process_id) : _handle(handle), _process_id(process_id) {}
    void* _handle;
    uint32_t _process_id;
};

// A child process started with its stdin from a pipe and its stdout + stderr into another pipe.
// Destroying it closes the process handle and the pipes that were not handed over: the child
// sees the end of its stdin.
class ChildProcess : private NonCopyableClassBase
{
public:
    ChildProcess();
    ~ChildProcess();

    // Starts the executable in the group (if the system does not allow that, outside it: then
    // it is not killed with the master). The child inherits this process' environment.
    // false: error_message tells why.
    bool start(const sys_string& executable, ChildProcessGroup& group, std::string& error_message);

    // reads the child's output (stdout + stderr); 0: the output was closed (the child exited)
    size_t read_output(char* buffer, size_t size);

    // true and the exit code when the child exits within the timeout
    bool wait_for_exit(unsigned ms_timeout, uint32_t& exit_code);

    // hands over the stdin pipe, see ChildInput; null when already handed over
    std::unique_ptr<ChildInput> take_input();

private:
    void* _process;
    uint32_t _process_id;
    void* _input_write;
    void* _output_read;
};

// --- the slave program (platform_win32_slave.cpp, linked into the slave only) ------------------

// Keeps the handshake output apart from what filters print: returns a stream to the process'
// original stdout (the pipe the master reads) and points stdout to stderr. NULL on failure.
FILE* take_over_stdout();

// false and the reason when the process has no usable stdin (the master's pipe)
bool check_input(std::string& error_message);

// Starts the thread reading the messages of the master (or agent) on stdin: the sockets handed
// over to this slave (see ChildInput::send_socket) wait in a queue for take_received_socket.
// false: the thread could not be started.
bool start_input_reader(std::string& error_message);

// Waits until the master closes stdin: the slave's work is done. false: a read error, with the
// reason.
bool wait_for_end_of_input(std::string& error_message);

// The next socket handed over to this process for the stream (0: the server's connections, see
// ChildInput::send_socket), a native socket (SOCKET / file descriptor); -1 after the timeout, -2
// when no more can come (the input ended). The plugin in the slave process reaches it through the
// exported functions MPP_SlaveTakeSocket / MPP_SlaveTakeStreamSocket of the slave executable (see
// take_handed_over_socket).
int64_t take_received_socket(uint32_t stream, unsigned ms_timeout);

// Loads a library (the AviSynth DLL) by name or path; it is never unloaded. NULL and the reason
// on failure.
void* load_library(const char* name, std::string& error_message);
void* library_symbol(void* library, const char* name);

// No error dialogs while the slave exits (filters failing in their destructors): on Windows the
// system error boxes, unhandled exceptions and the abort message of every loaded VC runtime.
void suppress_error_dialogs();

// ends the process at once (no destructors, no atexit handlers)
[[noreturn]] void exit_process(int exit_code);

// Ends the slave when the master process ends unexpectedly, while the slave is still working
// (before the end of its input). Windows: nothing to do, the master's job object kills it.
void exit_when_master_ends();

// Removes the named objects (events, shared memory) whose names start with prefix: what slaves
// killed before their cleanup left behind. Windows: nothing to do, the system removes an object
// with its last handle. POSIX: the names in /dev/shm; mapped views stay valid.
void remove_named_objects(const sys_string& prefix);

// --- named events (between processes) ----------------------------------------------------------

// Like a Win32 event object: manual reset (set() releases every waiter, stays signaled until
// reset()) or auto reset (one waiter, then reset). The server creates it, the clients open it
// by name.
class NamedEvent : private NonCopyableClassBase
{
public:
    // create: a new event, throws std::runtime_error when it can't be created or already exists;
    // otherwise opens an existing one, throws when it does not exist
    NamedEvent(const sys_string& name, bool create, bool manual_reset, bool initially_set);
    ~NamedEvent();

    void set();
    void reset();
    // true: signaled, false: timeout; throws std::runtime_error on failure
    bool wait(unsigned ms_timeout = WAIT_INFINITE);

private:
    void* _handle;
};

// --- named shared memory -----------------------------------------------------------------------

class SharedMapping : private NonCopyableClassBase
{
public:
    enum Result
    {
        OK,
        ALREADY_EXISTS, // create: the name is in use
        NOT_FOUND,      // open: no mapping with the name
        FAILED,         // could not create (e.g. out of memory)
        VIEW_FAILED      // created / opened, but not mapped (e.g. out of address space)
    };

    SharedMapping();
    ~SharedMapping();

    // a new mapping of size bytes, zero filled, mapped writable
    Result create(const sys_string& name, uint64_t size);
    // an existing mapping, mapped completely
    Result open(const sys_string& name, bool writable);
    // unmaps; the mapping itself lives on while another process has it mapped
    void close();

    uint8_t* data() const { return _view; }
    bool is_open() const { return _view != nullptr; }

private:
    void* _handle;
    uint8_t* _view;
    uint64_t _size;  // POSIX: for munmap
    bool _owner;     // POSIX: the creator removes the name when closing
    sys_string _name;
};

// --- TCP sockets (the network transport) -------------------------------------------------------

// An IPv4 or IPv6 address (an IPv4-mapped IPv6 address is stored as IPv4).
struct NetAddress
{
    int family = 0;        // 4 or 6, 0: none
    uint8_t bytes[16] = {}; // network order; IPv4: the first 4

    std::string text() const
    {
        char s[64];
        if (family == 4)
        {
            snprintf(s, sizeof(s), "%u.%u.%u.%u", bytes[0], bytes[1], bytes[2], bytes[3]);
        }
        else if (family == 6)
        {
            snprintf(s, sizeof(s), "%x:%x:%x:%x:%x:%x:%x:%x",
                bytes[0] << 8 | bytes[1], bytes[2] << 8 | bytes[3], bytes[4] << 8 | bytes[5], bytes[6] << 8 | bytes[7],
                bytes[8] << 8 | bytes[9], bytes[10] << 8 | bytes[11], bytes[12] << 8 | bytes[13], bytes[14] << 8 | bytes[15]);
        }
        else
        {
            snprintf(s, sizeof(s), "(none)");
        }
        return s;
    }
};

// parses a numeric address ("192.168.1.0", "::1"); false when it is not one
bool parse_numeric_address(const char* text, NetAddress& address);

// cryptographically secure random bytes (Windows: CryptGenRandom, POSIX: /dev/urandom); false on
// failure
bool random_bytes(void* data, size_t size);

// A connected or listening TCP socket. Windows: Winsock 2 with Windows XP compatible calls; the
// sockets this process creates are not inherited by its child processes (the slaves), otherwise
// a slave would keep a connection of another one open. Blocking I/O; the functions don't throw.
class Socket : private NonCopyableClassBase
{
public:
    // takes ownership of a native socket (SOCKET / file descriptor)
    explicit Socket(int64_t native);
    ~Socket();

    // A listening socket on 127.0.0.1 with a free port (written to port). NULL on failure.
    static std::unique_ptr<Socket> listen_loopback(int& port, std::string& error_message);

    // A listening socket on a numeric address ("0.0.0.0", "::", "192.168.1.20") and port.
    // NULL on failure.
    static std::unique_ptr<Socket> listen(const char* address, int port, std::string& error_message);

    // the address of the other end of a connected socket; false on failure
    bool peer_address(NetAddress& address) const;

    // Connects to host:port (a name or an address; IPv4 or IPv6). NULL on failure.
    static std::unique_ptr<Socket> connect(const char* host, int port, unsigned ms_timeout, std::string& error_message);

    // Waits for a connection on a listening socket: NULL on timeout or failure (error_message is
    // set on failure only).
    std::unique_ptr<Socket> accept(unsigned ms_timeout, std::string& error_message);

    // Sends / receives exactly size bytes. false: the connection is closed or broken
    // (error_message tells which).
    bool send_all(const void* data, size_t size, std::string& error_message);
    bool receive_all(void* data, size_t size, std::string& error_message);

    // true when data (or the end of the connection) can be read within the timeout
    bool wait_readable(unsigned ms_timeout);

    // Ends both directions: a thread blocked in receive_all on it returns. The socket stays open.
    void shutdown();

    // no delay for small messages, larger buffers for frames
    void set_stream_options();

    int64_t native() const { return _native; }
    // gives up the ownership: the caller closes it
    int64_t release();

private:
    int64_t _native;
};

// The plugin in a slave process: the next socket the master (or agent) handed over to this
// process for the stream (see take_received_socket), NULL after the timeout. ended is set when no
// more can come (the master closed the slave's input, or the process is not a slave).
std::unique_ptr<Socket> take_handed_over_socket(unsigned ms_timeout, bool& ended, uint32_t stream = 0);

// the process is a slave that can receive sockets (its executable has MPP_SlaveTakeSocket)
bool socket_handover_available();

} // namespace platform
