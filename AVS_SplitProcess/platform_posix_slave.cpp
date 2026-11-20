// POSIX (Linux) implementation of the slave program part of platform.h (linked into the slave only).

#include "common.h"
#include "platform.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mutex>
#include <signal.h>
#include <stdlib.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <utility>
#include <unistd.h>

namespace platform {

// set when the master closed our stdin: from then on the slave ends on its own
static std::atomic<bool> input_ended(false);

FILE* take_over_stdout()
{
    // the master closes its end of our output pipe after the handshake: writing to it must not
    // kill the process (filters printing later), the write just fails
    signal(SIGPIPE, SIG_IGN);
    const int fd = dup(STDOUT_FILENO);
    if (fd < 0)
    {
        return NULL;
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    // what filters print to stdout goes to stderr (the master reads the same pipe, but not
    // through our stream's buffer)
    dup2(STDERR_FILENO, STDOUT_FILENO);
    return fdopen(fd, "w");
}

bool check_input(std::string& error_message)
{
    if (fcntl(STDIN_FILENO, F_GETFD) < 0)
    {
        error_message = "Standard input not available.";
        return false;
    }
    return true;
}

// --- the master's messages on stdin (see ChildInput::send_socket) -------------------------------

static const uint32_t INPUT_MESSAGE_SOCKET = 1;        // no payload, the descriptor with SCM_RIGHTS
static const uint32_t INPUT_MESSAGE_STREAM_SOCKET = 2; // payload: u32 stream; the descriptor

static struct InputState
{
    std::mutex lock;
    std::condition_variable changed;
    // received, not taken yet: the stream (0: for the server) and the descriptor
    std::deque<std::pair<uint32_t, int> > sockets;
    bool ended = false;      // the master closed stdin, or a read error
    std::string error;       // the read error
} input_state;

// Reads exactly size bytes; descriptors that come with them (SCM_RIGHTS) are added to fds.
// false: the end of the input (the master closed it) or an error (error set).
static bool read_input(void* data, size_t size, std::deque<int>& fds, std::string& error)
{
    char* p = (char*)data;
    while (size > 0)
    {
        iovec iov;
        iov.iov_base = p;
        iov.iov_len = size;
        union
        {
            char buffer[CMSG_SPACE(sizeof(int) * 4)];
            cmsghdr align;
        } control;
        msghdr msg;
        memset(&msg, 0, sizeof(msg));
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = control.buffer;
        msg.msg_controllen = sizeof(control.buffer);
        const ssize_t n = recvmsg(STDIN_FILENO, &msg, MSG_CMSG_CLOEXEC);
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n < 0)
        {
            // stdin is not a socket: not started by a 2.2+ master; read like a pipe
            if (errno == ENOTSOCK)
            {
                const ssize_t r = read(STDIN_FILENO, p, size);
                if (r > 0)
                {
                    p += r;
                    size -= (size_t)r;
                    continue;
                }
                if (r == 0)
                {
                    return false;
                }
            }
            error = std::string("read failed: ") + strerror(errno);
            return false;
        }
        if (n == 0)
        {
            return false;
        }
        for (cmsghdr* cmsg = CMSG_FIRSTHDR(&msg); cmsg; cmsg = CMSG_NXTHDR(&msg, cmsg))
        {
            if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS)
            {
                const size_t count = (cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                for (size_t i = 0; i < count; i++)
                {
                    int fd;
                    memcpy(&fd, CMSG_DATA(cmsg) + i * sizeof(int), sizeof(int));
                    fds.push_back(fd);
                }
            }
        }
        p += n;
        size -= (size_t)n;
    }
    return true;
}

static void input_reader()
{
    std::string error;
    std::deque<int> fds;
    while (true)
    {
        uint32_t header[2]; // size of type + payload, type
        if (!read_input(header, sizeof(header), fds, error))
        {
            break;
        }
        uint32_t stream = 0;
        if (header[1] == INPUT_MESSAGE_STREAM_SOCKET && header[0] == 8 && !read_input(&stream, 4, fds, error))
        {
            break;
        }
        if (((header[1] == INPUT_MESSAGE_SOCKET && header[0] == 4) ||
            (header[1] == INPUT_MESSAGE_STREAM_SOCKET && header[0] == 8)) && !fds.empty())
        {
            std::lock_guard<std::mutex> guard(input_state.lock);
            input_state.sockets.push_back(std::make_pair(stream, fds.front()));
            fds.pop_front();
            input_state.changed.notify_all();
            continue;
        }
        error = "Unknown message from the master.";
        break;
    }
    for (int fd : fds)
    {
        close(fd);
    }
    input_ended = true;
    std::lock_guard<std::mutex> guard(input_state.lock);
    input_state.ended = true;
    input_state.error = error;
    input_state.changed.notify_all();
}

bool start_input_reader(std::string& error_message)
{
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
            [stream](const std::pair<uint32_t, int>& s) { return s.first == stream; });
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
    const int fd = it->second;
    input_state.sockets.erase(it);
    return fd;
}

void* load_library(const char* name, std::string& error_message)
{
    void* library = dlopen(name, RTLD_NOW | RTLD_LOCAL);
    if (!library)
    {
        const char* error = dlerror();
        error_message = error ? error : "dlopen failed";
    }
    return library;
}

void* library_symbol(void* library, const char* name)
{
    return dlsym(library, name);
}

void suppress_error_dialogs()
{
    // no error dialogs on POSIX
}

void exit_process(int exit_code)
{
    _exit(exit_code);
}

void exit_when_master_ends()
{
    const char* value = getenv("MPP_MASTER_PID");
    if (!value || !value[0])
    {
        return; // not started by MP_Pipeline
    }
    const pid_t master = (pid_t)atol(value);
    if (getppid() != master)
    {
        _exit(254); // the master is gone already
    }
    // When the master ends, the slave is reparented (to init or a subreaper): getppid() changes.
    // Unlike PR_SET_PDEATHSIG this does not depend on the master's thread that started us.
    // After the end of the input the slave finishes on its own (the watchdog in slave_main).
    std::thread([master] {
        while (!input_ended)
        {
            if (getppid() != master)
            {
                _exit(254);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
    }).detach();
}

} // namespace platform
