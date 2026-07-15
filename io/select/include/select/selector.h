#pragma once

#include <vector>
#include <unordered_map>
#include <chrono>

// ── Cross-platform socket / fd includes ────────────────────────────
#ifdef PLATFORM_WINDOWS
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #pragma comment(lib, "ws2_32.lib")
    using socket_t = SOCKET;
    constexpr socket_t INVALID_SOCK = INVALID_SOCKET;
#else
    #include <sys/select.h>
    #include <unistd.h>
    #include <fcntl.h>
    using socket_t = int;
    constexpr socket_t INVALID_SOCK = -1;
#endif

namespace select_lab {

// ── Selector ────────────────────────────────────────────────────────
//
// A C++17 wrapper around the POSIX select() system call.
// Manages a set of file descriptors and reports which ones are ready
// for I/O operations.
//
// This is a **polling-style** API: you call wait() to block until
// activity is detected, then iterate the list of active fds.
// ====================================================================

class Selector {
public:
    // ---- types ------------------------------------------------------
    enum class Event : int {
        READ  = 0x01,   // fd is readable (data available, or new connection)
        WRITE = 0x02,   // fd is writable (buffer space available)
        ERROR = 0x04    // fd has an exceptional condition (OOB data)
    };

    struct ActiveEvent {
        socket_t fd;
        int      events;   // bitmask of Event flags
    };

    // ---- construction / destruction ---------------------------------
    Selector();
    ~Selector();

    // non-copyable, movable
    Selector(const Selector&)            = delete;
    Selector& operator=(const Selector&) = delete;
    Selector(Selector&&)                 = default;
    Selector& operator=(Selector&&)      = default;

    // ---- fd management -----------------------------------------------
    // Register a new fd to watch. Returns false on failure (e.g. already added).
    bool add(socket_t fd, int events);

    // Update the event mask for an existing fd.
    bool modify(socket_t fd, int events);

    // Stop watching an fd.
    bool remove(socket_t fd);

    // Check whether an fd is currently being watched.
    bool contains(socket_t fd) const;

    // Total number of watched fds.
    size_t count() const;

    // Clear all watched fds.
    void clear();

    // ---- event loop --------------------------------------------------
    // Block until one or more watched fds become ready, or timeout.
    //
    // @param  out_events   filled with ActiveEvent entries for ready fds
    // @param  timeout_ms   max wait time in milliseconds; -1 = infinite
    // @return number of ready fds (0 if timeout), or -1 on error
    //
    // NOTE: On POSIX, select() modifies the fd_set in-place; you must
    // rebuild the fd_set on each call. This wrapper handles that.
    int wait(std::vector<ActiveEvent>& out_events, int timeout_ms = -1);

private:
    // ---- bookkeeping -------------------------------------------------
    struct Entry {
        socket_t fd;
        int      events;   // Event bitmask the user wants
    };

    std::vector<Entry> entries_;   // ordered list (rebuild fd_sets from this)

    // Rebuild fd_set from entries_ and call ::select().
    int do_select(std::vector<ActiveEvent>& out_events, int timeout_ms);
};

} // namespace select_lab
