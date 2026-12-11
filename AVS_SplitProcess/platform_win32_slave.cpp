// Win32 implementation of the slave program part of platform.h (linked into the slave only).
// Windows XP compatible: no Vista or newer API.

#include "common.h"
// Winsock 2 after Windows.h: WIN32_LEAN_AND_MEAN (common.h) keeps the old winsock.h out
#include <winsock2.h>
#include "platform.h"

#include <fcntl.h>
#include <io.h>
#include <Psapi.h>
#include <stdarg.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <sstream>
#include <string.h>
#include <thread>
#include <utility>

#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif

namespace platform {

static std::string error_text(const char* call, DWORD code)
{
    std::ostringstream ss;
    ss << call << " failed, code = " << code;
    return ss.str();
}

FILE* take_over_stdout()
{
    HANDLE stdout_handle_original = GetStdHandle(STD_OUTPUT_HANDLE);
    if (stdout_handle_original == INVALID_HANDLE_VALUE || !stdout_handle_original)
    {
        return NULL;
    }
    // our own, not inheritable handle of the pipe; the original one is closed
    HANDLE stdout_handle = INVALID_HANDLE_VALUE;
    if (!DuplicateHandle(GetCurrentProcess(), stdout_handle_original, GetCurrentProcess(), &stdout_handle, 0, FALSE,
        DUPLICATE_CLOSE_SOURCE | DUPLICATE_SAME_ACCESS))
    {
        return NULL;
    }
    // what filters print to stdout goes to stderr (the master reads the same pipe, but not
    // through our stream's buffer)
    SetStdHandle(STD_OUTPUT_HANDLE, GetStdHandle(STD_ERROR_HANDLE));
    const int fd = _open_osfhandle((intptr_t)stdout_handle, _O_TEXT);
    if (fd < 0)
    {
        return NULL;
    }
    return _fdopen(fd, "w");
}

bool check_input(std::string& error_message)
{
    HANDLE stdin_handle = GetStdHandle(STD_INPUT_HANDLE);
    if (!stdin_handle)
    {
        error_message = "Standard input not redirected.";
        return false;
    }
    if (stdin_handle == INVALID_HANDLE_VALUE)
    {
        error_message = error_text("GetStdHandle", GetLastError());
        return false;
    }
    return true;
}

// --- the master's messages on stdin (see ChildInput::send_socket) -------------------------------

static const uint32_t INPUT_MESSAGE_SOCKET = 1;        // payload: WSAPROTOCOL_INFOW
static const uint32_t INPUT_MESSAGE_STREAM_SOCKET = 2; // payload: u32 stream, WSAPROTOCOL_INFOW

static struct InputState
{
    std::mutex lock;
    std::condition_variable changed;
    // received, not taken yet: the stream (0: for the server) and the socket
    std::deque<std::pair<uint32_t, SOCKET> > sockets;
    bool ended = false;         // the master closed stdin, or a read error
    std::string error;          // the read error
} input_state;

// false: the end of the input (broken pipe: the master closed it) or an error (error set).
// The input is an anonymous pipe, a synchronous handle: a ReadFile waiting on it would block every
// other I/O call on the same handle in this process. On Windows XP the initialization of a DLL
// loaded meanwhile (avisynth.dll at the start, plugins while the script runs) queries stdin under
// the loader lock: a deadlock. So the reader waits with PeekNamedPipe and reads only what is there.
static bool read_input(HANDLE stdin_handle, void* data, DWORD size, std::string& error)
{
    static const bool is_pipe = GetFileType(stdin_handle) == FILE_TYPE_PIPE;
    char* p = (char*)data;
    while (size > 0)
    {
        DWORD want = size;
        if (is_pipe)
        {
            DWORD available = 0;
            if (!PeekNamedPipe(stdin_handle, NULL, 0, NULL, &available, NULL))
            {
                const DWORD code = GetLastError();
                if (code != ERROR_BROKEN_PIPE)
                {
                    error = error_text("PeekNamedPipe", code);
                }
                return false;
            }
            if (available == 0)
            {
                Sleep(10);
                continue;
            }
            want = available < size ? available : size;
        }
        DWORD bytes_read = 0;
        if (!ReadFile(stdin_handle, p, want, &bytes_read, NULL))
        {
            const DWORD code = GetLastError();
            if (code != ERROR_BROKEN_PIPE)
            {
                error = error_text("ReadFile", code);
            }
            return false;
        }
        if (bytes_read == 0)
        {
            return false;
        }
        p += bytes_read;
        size -= bytes_read;
    }
    return true;
}

static void input_reader()
{
    HANDLE stdin_handle = GetStdHandle(STD_INPUT_HANDLE);
    std::string error;
    while (true)
    {
        uint32_t header[2]; // size of type + payload, type
        if (!read_input(stdin_handle, header, sizeof(header), error))
        {
            break;
        }
        uint32_t stream = 0;
        if ((header[1] == INPUT_MESSAGE_SOCKET && header[0] == 4 + sizeof(WSAPROTOCOL_INFOW)) ||
            (header[1] == INPUT_MESSAGE_STREAM_SOCKET && header[0] == 8 + sizeof(WSAPROTOCOL_INFOW)))
        {
            if (header[1] == INPUT_MESSAGE_STREAM_SOCKET && !read_input(stdin_handle, &stream, 4, error))
            {
                break;
            }
            WSAPROTOCOL_INFOW info;
            if (!read_input(stdin_handle, &info, sizeof(info), error))
            {
                break;
            }
            SOCKET s = WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, &info, 0, WSA_FLAG_OVERLAPPED);
            if (s == INVALID_SOCKET)
            {
                // the connection is lost; its client sees the end of the connection
                continue;
            }
            std::lock_guard<std::mutex> guard(input_state.lock);
            input_state.sockets.push_back(std::make_pair(stream, s));
            input_state.changed.notify_all();
            continue;
        }
        error = "Unknown message from the master.";
        break;
    }
    std::lock_guard<std::mutex> guard(input_state.lock);
    input_state.ended = true;
    input_state.error = error;
    input_state.changed.notify_all();
}

bool start_input_reader(std::string& error_message)
{
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
    try
    {
        std::thread(input_reader).detach();
    } catch (const std::exception& e) {
        error_message = std::string("Unable to start the input reader: ") + e.what();
        return false;
    }
    return true;
}

bool wait_for_end_of_input(std::string& error_message)
{
    std::unique_lock<std::mutex> guard(input_state.lock);
    input_state.changed.wait(guard, [] { return input_state.ended; });
    if (!input_state.error.empty())
    {
        error_message = input_state.error;
        return false;
    }
    return true; // the master closed its end: the normal way to end
}

int64_t take_received_socket(uint32_t stream, unsigned ms_timeout)
{
    std::unique_lock<std::mutex> guard(input_state.lock);
    auto find = [stream] {
        return std::find_if(input_state.sockets.begin(), input_state.sockets.end(),
            [stream](const std::pair<uint32_t, SOCKET>& s) { return s.first == stream; });
    };
    auto ready = [&] { return find() != input_state.sockets.end() || input_state.ended; };
    if (ms_timeout == WAIT_INFINITE)
    {
        input_state.changed.wait(guard, ready);
    }
    else
    {
        input_state.changed.wait_for(guard, std::chrono::milliseconds(ms_timeout), ready);
    }
    auto it = find();
    if (it == input_state.sockets.end())
    {
        return input_state.ended ? -2 : -1;
    }
    const SOCKET s = it->second;
    input_state.sockets.erase(it);
    return (int64_t)s;
}

void* load_library(const char* name, std::string& error_message)
{
    HMODULE module = LoadLibraryA(name);
    if (!module)
    {
        error_message = error_text("LoadLibrary", GetLastError());
    }
    return module;
}

void* library_symbol(void* library, const char* name)
{
    return (void*)GetProcAddress((HMODULE)library, name);
}

// --- error dialog suppression ------------------------------------------------------------------

typedef unsigned int (__cdecl *_set_abort_behavior_t)(unsigned int _Flags, unsigned int _Mask);
typedef int (__cdecl *_set_error_mode_t)(int _Mode);

static LONG WINAPI exit_on_unhandled_exception(struct _EXCEPTION_POINTERS*)
{
    ExitProcess(255);
    return EXCEPTION_EXECUTE_HANDLER;
}

#ifdef _DEBUG
static void error_box(const char* format, ...)
{
    char message[16384];
    va_list va;
    va_start(va, format);
    vsnprintf(message, sizeof(message), format, va);
    va_end(va);
    MessageBoxA(NULL, message, "Message", MB_OK);
}
#endif

void suppress_error_dialogs()
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(exit_on_unhandled_exception);
#if defined(_MSC_VER) || defined(_UCRT)
    // the old msvcrt.dll of MinGW (MSYS2 MINGW32 / MINGW64) has no _set_abort_behavior;
    // the loop below sets it in every loaded VC runtime anyway
    _set_abort_behavior(0, _CALL_REPORTFAULT | _WRITE_ABORT_MSG);
#endif
    _set_error_mode(_OUT_TO_STDERR);

    // Dirty hack to silence the abort message box of the other versions of the VC runtime
    DWORD bytes_needed = 0;
    static HMODULE modules[16384];
    memset(modules, 0, sizeof(modules));
    if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &bytes_needed))
    {
#ifdef _DEBUG
        error_box("EnumProcessModules failed (%lu)", GetLastError());
#endif
        return;
    }
    for (size_t i = 0; i < bytes_needed / sizeof(HMODULE); i++)
    {
        char module_file_name[MAX_PATH + 1];
        memset(module_file_name, 0, sizeof(module_file_name));
        if (!GetModuleFileNameA(modules[i], module_file_name, MAX_PATH))
        {
#ifdef _DEBUG
            error_box("GetModuleFileName failed (%lu, %p)", GetLastError(), (void*)modules[i]);
#endif
            continue;
        }
        const char* pos = strrchr(module_file_name, '\\');
        const char* name = pos ? pos + 1 : module_file_name;
        if (_strnicmp(name, "msvcr", 5) != 0)
        {
            // not a VC runtime
            continue;
        }
        _set_abort_behavior_t sab = (_set_abort_behavior_t)GetProcAddress(modules[i], "_set_abort_behavior");
        if (sab)
        {
            sab(0, _CALL_REPORTFAULT | _WRITE_ABORT_MSG);
        }
        _set_error_mode_t sem = (_set_error_mode_t)GetProcAddress(modules[i], "_set_error_mode");
        if (sem)
        {
            sem(_OUT_TO_STDERR);
        }
    }
}

void exit_process(int exit_code)
{
    ExitProcess((UINT)exit_code);
}

void exit_when_master_ends()
{
    // the master's job object (kill-on-close) kills the slave
}

} // namespace platform
