// Win32 implementation of platform.h. Windows XP compatible: no Vista or newer API.

#define UNICODE
#define _UNICODE

#include "common.h"
// Winsock 2 after Windows.h: WIN32_LEAN_AND_MEAN (common.h) keeps the old winsock.h out
#include <winsock2.h>
#include <ws2tcpip.h>
#include "platform.h"

#include <rpc.h>
#include <wincrypt.h>
#include <stdlib.h>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "advapi32.lib")
#endif

namespace platform {

// --- processes and threads ---------------------------------------------------------------------

uint32_t current_process_id()
{
    return GetCurrentProcessId();
}

uint32_t current_thread_id()
{
    return GetCurrentThreadId();
}

bool is_process_alive(uint32_t process_id)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, process_id);
    if (!process)
    {
        // no such process (any more), or no access: treated as gone, as before
        return false;
    }
    DWORD exit_code = 0;
    const BOOL result = GetExitCodeProcess(process, &exit_code);
    CloseHandle(process);
    return result && exit_code == STILL_ACTIVE;
}

// --- processors --------------------------------------------------------------------------------

int processor_count()
{
    SYSTEM_INFO si;
    memset(&si, 0, sizeof(si));
    GetSystemInfo(&si);
    return si.dwNumberOfProcessors > 0 ? (int)si.dwNumberOfProcessors : 1;
}

// --- misc --------------------------------------------------------------------------------------

std::string new_unique_id()
{
    UUID uuid;
    if (UuidCreate(&uuid) != RPC_S_OK)
    {
        return std::string();
    }
    RPC_CSTR text = NULL;
    if (UuidToStringA(&uuid, &text) != RPC_S_OK || !text)
    {
        return std::string();
    }
    std::string result((const char*)text);
    RpcStringFreeA(&text);
    return result;
}

void debug_output(const char* text)
{
    OutputDebugStringA(text);
}

// --- text --------------------------------------------------------------------------------------

static UINT ansi_code_page()
{
    return AreFileApisANSI() ? CP_ACP : CP_OEMCP;
}

static std::wstring multibyte_to_wide(const std::string& s, UINT code_page)
{
    if (s.empty()) return std::wstring();
    const int len = MultiByteToWideChar(code_page, 0, s.data(), (int)s.size(), NULL, 0);
    std::wstring result(len, L'\0');
    MultiByteToWideChar(code_page, 0, s.data(), (int)s.size(), &result[0], len);
    return result;
}

static std::string wide_to_multibyte(const std::wstring& s, UINT code_page)
{
    if (s.empty()) return std::string();
    const int len = WideCharToMultiByte(code_page, 0, s.data(), (int)s.size(), NULL, 0, NULL, NULL);
    std::string result(len, '\0');
    // characters the code page does not have become '?'
    WideCharToMultiByte(code_page, 0, s.data(), (int)s.size(), &result[0], len, NULL, NULL);
    return result;
}

std::string ansi_to_utf8(const std::string& s)
{
    return wide_to_multibyte(multibyte_to_wide(s, ansi_code_page()), CP_UTF8);
}

std::string utf8_to_ansi(const std::string& s)
{
    return wide_to_multibyte(multibyte_to_wide(s, CP_UTF8), ansi_code_page());
}

sys_string utf8_to_sys(const std::string& s)
{
    return multibyte_to_wide(s, CP_UTF8);
}

std::string sys_to_utf8(const sys_string& s)
{
    return wide_to_multibyte(s, CP_UTF8);
}

std::string sys_to_ansi(const sys_string& s)
{
    return wide_to_multibyte(s, ansi_code_page());
}

// --- files, modules, environment ---------------------------------------------------------------

sys_string module_path()
{
    HMODULE module = NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        (LPCWSTR)&module_path, &module))
    {
        return sys_string();
    }
    std::vector<wchar_t> buffer(MAX_PATH);
    while (true)
    {
        const DWORD len = GetModuleFileNameW(module, &buffer[0], (DWORD)buffer.size());
        if (len == 0)
        {
            return sys_string();
        }
        if (len < buffer.size())
        {
            return sys_string(&buffer[0], len);
        }
        // truncated (XP does not report it with an error): try a larger buffer
        if (buffer.size() >= 32768)
        {
            return sys_string();
        }
        buffer.resize(buffer.size() * 2);
    }
}

bool file_exists(const sys_string& path)
{
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool get_environment_variable(const char* name, std::string& value)
{
    const DWORD size = GetEnvironmentVariableA(name, NULL, 0);
    if (size == 0)
    {
        return false;
    }
    std::vector<char> buffer(size + 1, 0);
    const DWORD len = GetEnvironmentVariableA(name, &buffer[0], size);
    if (len == 0 || len >= size + 1)
    {
        return false;
    }
    value.assign(&buffer[0], len);
    return true;
}

bool get_environment_variable(const SYSCHAR* name, sys_string& value)
{
    const DWORD size = GetEnvironmentVariableW(name, NULL, 0);
    if (size == 0)
    {
        return false;
    }
    std::vector<wchar_t> buffer(size + 1, 0);
    const DWORD len = GetEnvironmentVariableW(name, &buffer[0], size);
    if (len == 0 || len >= size + 1)
    {
        return false;
    }
    value.assign(&buffer[0], len);
    return true;
}

const char* slave_executable_suffix()
{
    return ".slave.exe";
}

const char* default_avisynth_library()
{
    return "avisynth.dll";
}

bool supports_other_platforms()
{
#if defined(_M_ARM64) || defined(__aarch64__)
    // Windows on ARM64: no other platform pair is shipped, "### platform:" is ignored (a native
    // slave), so that scripts written for x86 / x64 run unchanged, as on Linux
    return false;
#else
    return true;
#endif
}

bool set_environment_variable(const char* name, const char* value)
{
    return SetEnvironmentVariableA(name, value) != 0;
}

bool set_environment_variable(const SYSCHAR* name, const SYSCHAR* value)
{
    return SetEnvironmentVariableW(name, value) != 0;
}

// --- child processes ---------------------------------------------------------------------------

static std::string error_text(const char* call, DWORD code)
{
    std::ostringstream ss;
    ss << call << " failed, code = " << code;
    return ss.str();
}

static void close_handle(void*& handle)
{
    if (handle)
    {
        CloseHandle((HANDLE)handle);
        handle = NULL;
    }
}

// Held while starting a child process and while creating a socket until it is made
// non-inheritable: the child processes inherit every inheritable handle (bInheritHandles, the
// pipes need it), and a socket of this process in a slave would keep that connection open.
static std::mutex& inherit_lock()
{
    static std::mutex lock;
    return lock;
}

ChildProcessGroup::ChildProcessGroup() : _job(NULL), _kill_on_destroy(true)
{
    HANDLE job = CreateJobObjectW(NULL, NULL);
    if (!job)
    {
        throw std::runtime_error(error_text("CreateJobObject", GetLastError()));
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit_info;
    memset(&limit_info, 0, sizeof(limit_info));
    limit_info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit_info, sizeof(limit_info)))
    {
        const DWORD code = GetLastError();
        CloseHandle(job);
        throw std::runtime_error(error_text("SetInformationJobObject", code));
    }
    _job = job;
}

ChildProcessGroup::~ChildProcessGroup()
{
    if (!_kill_on_destroy)
    {
        // a normal end: lift kill-on-close, so the slaves can clean up and terminate themselves
        // and the master does not need to wait for them
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit_info;
        memset(&limit_info, 0, sizeof(limit_info));
        SetInformationJobObject((HANDLE)_job, JobObjectExtendedLimitInformation, &limit_info, sizeof(limit_info));
    }
    // with kill-on-close still set, closing the last handle of the job kills its processes
    close_handle(_job);
}

void ChildProcessGroup::set_kill_on_destroy(bool kill)
{
    _kill_on_destroy = kill;
}

ChildInput::~ChildInput()
{
    close_handle(_handle);
}

ChildProcess::ChildProcess() : _process(NULL), _process_id(0), _input_write(NULL), _output_read(NULL)
{
}

ChildProcess::~ChildProcess()
{
    close_handle(_process);
    close_handle(_input_write);
    close_handle(_output_read);
}

bool ChildProcess::start(const sys_string& executable, ChildProcessGroup& group, std::string& error_message)
{
    HANDLE input_read = NULL, input_write = NULL, output_read = NULL, output_write = NULL;
    // the child's ends of the pipes are inherited, ours are not
    SECURITY_ATTRIBUTES pipe_attrs;
    memset(&pipe_attrs, 0, sizeof(pipe_attrs));
    pipe_attrs.nLength = sizeof(pipe_attrs);
    pipe_attrs.bInheritHandle = TRUE;
    auto close_child_ends = [&] {
        if (input_read) CloseHandle(input_read);
        if (output_write) CloseHandle(output_write);
        input_read = output_write = NULL;
    };
    if (!CreatePipe(&input_read, &input_write, &pipe_attrs, 0))
    {
        error_message = error_text("CreatePipe", GetLastError());
        return false;
    }
    _input_write = input_write;
    if (!SetHandleInformation(input_write, HANDLE_FLAG_INHERIT, 0))
    {
        error_message = error_text("SetHandleInformation", GetLastError());
        close_child_ends();
        return false;
    }
    if (!CreatePipe(&output_read, &output_write, &pipe_attrs, 0))
    {
        error_message = error_text("CreatePipe", GetLastError());
        close_child_ends();
        return false;
    }
    _output_read = output_read;
    if (!SetHandleInformation(output_read, HANDLE_FLAG_INHERIT, 0))
    {
        error_message = error_text("SetHandleInformation", GetLastError());
        close_child_ends();
        return false;
    }

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdInput = input_read;
    si.hStdError = output_write;
    si.hStdOutput = output_write;
    si.wShowWindow = SW_HIDE;
    BOOL created = FALSE;
    DWORD create_error = 0;
    {
        // no socket of this process is inheritable in the meantime (see inherit_lock)
        std::lock_guard<std::mutex> inherit_guard(inherit_lock());
        // CREATE_BREAKAWAY_FROM_JOB: the master itself may be in a job (placed there by Windows or
        // the host); without the flag the child would be in that job too, and assigning it to the
        // group's job would fail
        created = CreateProcessW(executable.c_str(), NULL, NULL, NULL, TRUE,
            CREATE_NO_WINDOW | CREATE_BREAKAWAY_FROM_JOB, NULL, NULL, &si, &pi);
        if (!created && GetLastError() == ERROR_ACCESS_DENIED)
        {
            // the master's job does not allow breaking away (no JOB_OBJECT_LIMIT_BREAKAWAY_OK)
            created = CreateProcessW(executable.c_str(), NULL, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
        }
        create_error = GetLastError();
    }
    close_child_ends();
    if (!created)
    {
        error_message = error_text("CreateProcess", create_error);
        return false;
    }
    CloseHandle(pi.hThread);
    _process = pi.hProcess;
    _process_id = pi.dwProcessId;
    // a failure is no error: the slave is just not killed when the master ends unexpectedly
    AssignProcessToJobObject((HANDLE)group._job, pi.hProcess);
    return true;
}

size_t ChildProcess::read_output(char* buffer, size_t size)
{
    DWORD bytes_read = 0;
    if (!_output_read || size == 0 || !ReadFile((HANDLE)_output_read, buffer, (DWORD)size, &bytes_read, NULL))
    {
        return 0;
    }
    return bytes_read;
}

bool ChildProcess::wait_for_exit(unsigned ms_timeout, uint32_t& exit_code)
{
    if (!_process)
    {
        return false;
    }
    WaitForSingleObject((HANDLE)_process, ms_timeout == WAIT_INFINITE ? INFINITE : (DWORD)ms_timeout);
    DWORD code = 0;
    if (!GetExitCodeProcess((HANDLE)_process, &code) || code == STILL_ACTIVE)
    {
        return false;
    }
    exit_code = code;
    return true;
}

std::unique_ptr<ChildInput> ChildProcess::take_input()
{
    if (!_input_write)
    {
        return std::unique_ptr<ChildInput>();
    }
    std::unique_ptr<ChildInput> input(new ChildInput(_input_write, _process_id));
    _input_write = NULL;
    return input;
}

void remove_named_objects(const sys_string&)
{
    // the system removes a named object with its last handle
}

// --- named events ------------------------------------------------------------------------------

NamedEvent::NamedEvent(const sys_string& name, bool create, bool manual_reset, bool initially_set) :
    _handle(NULL)
{
    SetLastError(ERROR_SUCCESS);
    HANDLE handle = create
        ? CreateEventW(NULL, manual_reset ? TRUE : FALSE, initially_set ? TRUE : FALSE, name.c_str())
        : OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, name.c_str());
    if (!handle)
    {
        throw std::runtime_error(create ? "Unable to create event." : "Unable to open event.");
    }
    if (create && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        CloseHandle(handle);
        throw std::runtime_error("The event already exists.");
    }
    _handle = handle;
}

NamedEvent::~NamedEvent()
{
    CloseHandle((HANDLE)_handle);
}

void NamedEvent::set()
{
    SetEvent((HANDLE)_handle);
}

void NamedEvent::reset()
{
    ResetEvent((HANDLE)_handle);
}

bool NamedEvent::wait(unsigned ms_timeout)
{
    const DWORD result = WaitForSingleObject((HANDLE)_handle, ms_timeout == WAIT_INFINITE ? INFINITE : (DWORD)ms_timeout);
    switch (result)
    {
    case WAIT_OBJECT_0:
        return true;
    case WAIT_TIMEOUT:
        return false;
    default:
        std::ostringstream error_msg;
        error_msg << "Error when waiting on the event, return value: " << result << " error code: " << GetLastError();
        throw std::runtime_error(error_msg.str());
    }
}

// --- named shared memory -----------------------------------------------------------------------

SharedMapping::SharedMapping() : _handle(NULL), _view(nullptr), _size(0), _owner(false)
{
}

SharedMapping::~SharedMapping()
{
    close();
}

void SharedMapping::close()
{
    if (_view)
    {
        UnmapViewOfFile(_view);
        _view = nullptr;
    }
    if (_handle)
    {
        CloseHandle((HANDLE)_handle);
        _handle = NULL;
    }
}

SharedMapping::Result SharedMapping::create(const sys_string& name, uint64_t size)
{
    close();
    SetLastError(ERROR_SUCCESS);
    HANDLE handle = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
        (DWORD)(size >> 32), (DWORD)(size & 0xFFFFFFFF), name.c_str());
    if (!handle)
    {
        return FAILED;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        CloseHandle(handle);
        return ALREADY_EXISTS;
    }
    _handle = handle;
    _view = (uint8_t*)MapViewOfFile(handle, FILE_MAP_WRITE, 0, 0, 0);
    if (!_view)
    {
        close();
        return VIEW_FAILED;
    }
    return OK;
}

SharedMapping::Result SharedMapping::open(const sys_string& name, bool writable)
{
    close();
    HANDLE handle = OpenFileMappingW(writable ? FILE_MAP_WRITE : FILE_MAP_READ, FALSE, name.c_str());
    if (!handle)
    {
        return NOT_FOUND;
    }
    _handle = handle;
    _view = (uint8_t*)MapViewOfFile(handle, writable ? FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, 0);
    if (!_view)
    {
        close();
        return VIEW_FAILED;
    }
    return OK;
}

// --- TCP sockets -------------------------------------------------------------------------------

static void net_init()
{
    static std::once_flag once;
    std::call_once(once, [] {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    });
}

// INVALID_SOCKET is ~0 of the pointer size: -1 in the 64 bit value on both bitnesses
static int64_t to_native(SOCKET s)
{
    return s == INVALID_SOCKET ? -1 : (int64_t)s;
}

static SOCKET to_socket(int64_t native)
{
    return native < 0 ? INVALID_SOCKET : (SOCKET)native;
}

static std::string wsa_error_text(const char* call, int code)
{
    std::ostringstream ss;
    ss << call << " failed, code = " << code;
    return ss.str();
}

// not inherited by the child processes (see inherit_lock); call with inherit_lock held
static void make_not_inheritable(SOCKET s)
{
    SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
}

static bool wait_socket(SOCKET s, bool for_write, unsigned ms_timeout)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv;
    tv.tv_sec = (long)(ms_timeout / 1000);
    tv.tv_usec = (long)((ms_timeout % 1000) * 1000);
    const int r = for_write
        ? select(0, NULL, &set, NULL, ms_timeout == WAIT_INFINITE ? NULL : &tv)
        : select(0, &set, NULL, NULL, ms_timeout == WAIT_INFINITE ? NULL : &tv);
    return r > 0;
}

// a new socket, not inheritable; INVALID_SOCKET and the error code on failure
static SOCKET new_socket(int family, int& error_code)
{
    std::lock_guard<std::mutex> guard(inherit_lock());
    SOCKET s = socket(family, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
    {
        error_code = WSAGetLastError();
        return INVALID_SOCKET;
    }
    make_not_inheritable(s);
    return s;
}

Socket::Socket(int64_t native) : _native(native)
{
}

Socket::~Socket()
{
    if (_native >= 0)
    {
        closesocket(to_socket(_native));
    }
}

int64_t Socket::release()
{
    const int64_t native = _native;
    _native = -1;
    return native;
}

std::unique_ptr<Socket> Socket::listen_loopback(int& port, std::string& error_message)
{
    net_init();
    int code = 0;
    SOCKET s = new_socket(AF_INET, code);
    if (s == INVALID_SOCKET)
    {
        error_message = wsa_error_text("socket", code);
        return nullptr;
    }
    std::unique_ptr<Socket> result(new Socket(to_native(s)));
    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(s, (sockaddr*)&addr, sizeof(addr)) != 0)
    {
        error_message = wsa_error_text("bind", WSAGetLastError());
        return nullptr;
    }
    if (::listen(s, SOMAXCONN) != 0)
    {
        error_message = wsa_error_text("listen", WSAGetLastError());
        return nullptr;
    }
    int len = sizeof(addr);
    if (getsockname(s, (sockaddr*)&addr, &len) != 0)
    {
        error_message = wsa_error_text("getsockname", WSAGetLastError());
        return nullptr;
    }
    port = ntohs(addr.sin_port);
    return result;
}

std::unique_ptr<Socket> Socket::connect(const char* host, int port, unsigned ms_timeout, std::string& error_message)
{
    net_init();
    addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* list = NULL;
    const std::string port_text = std::to_string(port);
    const int gai = getaddrinfo(host, port_text.c_str(), &hints, &list);
    if (gai != 0)
    {
        error_message = std::string("Unable to resolve ") + host + ": " + wsa_error_text("getaddrinfo", gai);
        return nullptr;
    }
    error_message = std::string("Unable to connect to ") + host + ":" + port_text;
    std::unique_ptr<Socket> result;
    for (addrinfo* ai = list; ai && !result; ai = ai->ai_next)
    {
        int code = 0;
        SOCKET s = new_socket(ai->ai_family, code);
        if (s == INVALID_SOCKET)
        {
            error_message += ": " + wsa_error_text("socket", code);
            continue;
        }
        // non-blocking connect, for the timeout
        u_long non_blocking = 1;
        ioctlsocket(s, FIONBIO, &non_blocking);
        bool connected = ::connect(s, ai->ai_addr, (int)ai->ai_addrlen) == 0;
        if (!connected && WSAGetLastError() == WSAEWOULDBLOCK && wait_socket(s, true, ms_timeout))
        {
            int so_error = 0;
            int len = sizeof(so_error);
            connected = getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&so_error, &len) == 0 && so_error == 0;
            if (!connected)
            {
                error_message += ": " + wsa_error_text("connect", so_error);
            }
        }
        else if (!connected)
        {
            error_message += ": connection timed out or refused";
        }
        if (!connected)
        {
            closesocket(s);
            continue;
        }
        non_blocking = 0;
        ioctlsocket(s, FIONBIO, &non_blocking);
        result.reset(new Socket(to_native(s)));
    }
    freeaddrinfo(list);
    if (result)
    {
        error_message.clear();
    }
    return result;
}

std::unique_ptr<Socket> Socket::accept(unsigned ms_timeout, std::string& error_message)
{
    const SOCKET listener = to_socket(_native);
    if (!wait_socket(listener, false, ms_timeout))
    {
        return nullptr;
    }
    std::lock_guard<std::mutex> guard(inherit_lock());
    SOCKET s = ::accept(listener, NULL, NULL);
    if (s == INVALID_SOCKET)
    {
        error_message = wsa_error_text("accept", WSAGetLastError());
        return nullptr;
    }
    make_not_inheritable(s);
    return std::unique_ptr<Socket>(new Socket(to_native(s)));
}

bool Socket::send_all(const void* data, size_t size, std::string& error_message)
{
    const char* p = (const char*)data;
    while (size > 0)
    {
        const int chunk = (int)(size < (1u << 20) ? size : (1u << 20));
        const int n = send(to_socket(_native), p, chunk, 0);
        if (n <= 0)
        {
            error_message = wsa_error_text("send", WSAGetLastError());
            return false;
        }
        p += n;
        size -= (size_t)n;
    }
    return true;
}

bool Socket::receive_all(void* data, size_t size, std::string& error_message)
{
    char* p = (char*)data;
    while (size > 0)
    {
        const int chunk = (int)(size < (1u << 20) ? size : (1u << 20));
        const int n = recv(to_socket(_native), p, chunk, 0);
        if (n == 0)
        {
            error_message = "the connection was closed";
            return false;
        }
        if (n < 0)
        {
            error_message = wsa_error_text("recv", WSAGetLastError());
            return false;
        }
        p += n;
        size -= (size_t)n;
    }
    return true;
}

bool Socket::wait_readable(unsigned ms_timeout)
{
    return wait_socket(to_socket(_native), false, ms_timeout);
}

void Socket::shutdown()
{
    if (_native >= 0)
    {
        ::shutdown(to_socket(_native), SD_BOTH);
    }
}

void Socket::set_stream_options()
{
    const SOCKET s = to_socket(_native);
    BOOL no_delay = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&no_delay, sizeof(no_delay));
    int buffer_size = 4 * 1024 * 1024;
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char*)&buffer_size, sizeof(buffer_size));
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&buffer_size, sizeof(buffer_size));
}

static bool to_net_address(const sockaddr* sa, NetAddress& a)
{
    if (sa->sa_family == AF_INET)
    {
        a.family = 4;
        memcpy(a.bytes, &((const sockaddr_in*)sa)->sin_addr, 4);
        return true;
    }
    if (sa->sa_family == AF_INET6)
    {
        const uint8_t* b = (const uint8_t*)&((const sockaddr_in6*)sa)->sin6_addr;
        static const uint8_t mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
        if (memcmp(b, mapped, 12) == 0)
        {
            a.family = 4;
            memcpy(a.bytes, b + 12, 4);
        }
        else
        {
            a.family = 6;
            memcpy(a.bytes, b, 16);
        }
        return true;
    }
    return false;
}

bool parse_numeric_address(const char* text, NetAddress& address)
{
    net_init();
    addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_flags = AI_NUMERICHOST;
    addrinfo* list = NULL;
    if (getaddrinfo(text, NULL, &hints, &list) != 0 || !list)
    {
        return false;
    }
    const bool ok = to_net_address(list->ai_addr, address);
    freeaddrinfo(list);
    return ok;
}

std::unique_ptr<Socket> Socket::listen(const char* address, int port, std::string& error_message)
{
    net_init();
    addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_NUMERICHOST | AI_PASSIVE;
    addrinfo* list = NULL;
    const std::string port_text = std::to_string(port);
    if (getaddrinfo(address, port_text.c_str(), &hints, &list) != 0 || !list)
    {
        error_message = std::string("Invalid listening address: ") + address;
        return nullptr;
    }
    int code = 0;
    SOCKET s = new_socket(list->ai_family, code);
    if (s == INVALID_SOCKET)
    {
        freeaddrinfo(list);
        error_message = wsa_error_text("socket", code);
        return nullptr;
    }
    std::unique_ptr<Socket> result(new Socket(to_native(s)));
    // no other program may take the port over while we listen on it
    BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&exclusive, sizeof(exclusive));
#ifdef IPV6_V6ONLY
    if (list->ai_family == AF_INET6)
    {
        // "::": IPv4 too, where the system can (not on XP)
        DWORD v6only = 0;
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&v6only, sizeof(v6only));
    }
#endif
    const bool bound = bind(s, list->ai_addr, (int)list->ai_addrlen) == 0;
    const int bind_error = WSAGetLastError();
    freeaddrinfo(list);
    if (!bound)
    {
        error_message = "Unable to listen on " + std::string(address) + ":" + port_text + ": " + wsa_error_text("bind", bind_error);
        return nullptr;
    }
    if (::listen(s, SOMAXCONN) != 0)
    {
        error_message = wsa_error_text("listen", WSAGetLastError());
        return nullptr;
    }
    return result;
}

bool Socket::peer_address(NetAddress& address) const
{
    sockaddr_storage ss;
    int len = sizeof(ss);
    if (getpeername(to_socket(_native), (sockaddr*)&ss, &len) != 0)
    {
        return false;
    }
    return to_net_address((const sockaddr*)&ss, address);
}

bool random_bytes(void* data, size_t size)
{
    HCRYPTPROV provider = 0;
    if (!CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT | CRYPT_SILENT))
    {
        return false;
    }
    const BOOL ok = CryptGenRandom(provider, (DWORD)size, (BYTE*)data);
    CryptReleaseContext(provider, 0);
    return ok != FALSE;
}

// the messages on a slave's stdin: u32 size of what follows (type + payload), u32 type, payload
static const uint32_t INPUT_MESSAGE_SOCKET = 1;        // payload: WSAPROTOCOL_INFOW
static const uint32_t INPUT_MESSAGE_STREAM_SOCKET = 2; // payload: u32 stream, WSAPROTOCOL_INFOW

bool ChildInput::send_socket(Socket& socket, std::string& error_message, uint32_t stream)
{
    WSAPROTOCOL_INFOW info;
    memset(&info, 0, sizeof(info));
    if (WSADuplicateSocketW(to_socket(socket.native()), (DWORD)_process_id, &info) != 0)
    {
        error_message = wsa_error_text("WSADuplicateSocket", WSAGetLastError());
        return false;
    }
    // WSAPROTOCOL_INFOW has no pointers: the same layout for a slave of the other bitness
    uint8_t message[12 + sizeof(info)];
    const uint32_t extra = stream != 0 ? 4 : 0;
    const uint32_t size = 4 + extra + (uint32_t)sizeof(info);
    memcpy(message, &size, 4);
    memcpy(message + 4, stream != 0 ? &INPUT_MESSAGE_STREAM_SOCKET : &INPUT_MESSAGE_SOCKET, 4);
    memcpy(message + 8, &stream, extra);
    memcpy(message + 8 + extra, &info, sizeof(info));
    const DWORD message_size = 8 + extra + (DWORD)sizeof(info);
    DWORD written = 0;
    if (!WriteFile((HANDLE)_handle, message, message_size, &written, NULL) || written != message_size)
    {
        error_message = error_text("WriteFile", GetLastError());
        return false;
    }
    return true;
}

typedef int64_t (*MPP_SlaveTakeSocket_t)(unsigned ms_timeout);
typedef int64_t (*MPP_SlaveTakeStreamSocket_t)(uint32_t stream, unsigned ms_timeout);

static MPP_SlaveTakeSocket_t slave_take_socket_function()
{
    return (MPP_SlaveTakeSocket_t)GetProcAddress(GetModuleHandleW(NULL), "MPP_SlaveTakeSocket");
}

static MPP_SlaveTakeStreamSocket_t slave_take_stream_socket_function()
{
    return (MPP_SlaveTakeStreamSocket_t)GetProcAddress(GetModuleHandleW(NULL), "MPP_SlaveTakeStreamSocket");
}

bool socket_handover_available()
{
    return slave_take_socket_function() != NULL;
}

std::unique_ptr<Socket> take_handed_over_socket(unsigned ms_timeout, bool& ended, uint32_t stream)
{
    net_init();
    int64_t native = -2;
    if (stream == 0)
    {
        MPP_SlaveTakeSocket_t take = slave_take_socket_function();
        if (take)
        {
            native = take(ms_timeout);
        }
    }
    else
    {
        MPP_SlaveTakeStreamSocket_t take = slave_take_stream_socket_function();
        if (take)
        {
            native = take(stream, ms_timeout);
        }
    }
    ended = native == -2;
    return native < 0 ? nullptr : std::unique_ptr<Socket>(new Socket(native));
}

} // namespace platform
