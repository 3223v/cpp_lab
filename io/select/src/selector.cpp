#include "select/selector.h"

#include <algorithm>
#include <cstring>
#include <cerrno>

#ifdef PLATFORM_WINDOWS
    // Nothing extra needed beyond winsock2 (included in selector.h)
#else
    #include <sys/time.h>   // struct timeval
    #include <sys/types.h>
#endif

namespace select_lab {

// ── construction / destruction ──────────────────────────────────────
Selector::Selector() {
    // TODO: any platform init (e.g. WSAStartup on Windows) goes here
}

Selector::~Selector() {
    // TODO: any platform cleanup (e.g. WSACleanup on Windows) goes here
}

// ── fd management ───────────────────────────────────────────────────
bool Selector::add(socket_t fd, int events) {
    // TODO: reject invalid fd (< 0 on POSIX, INVALID_SOCKET on Windows)
    // TODO: reject if fd already in entries_
    // TODO: push Entry{fd, events} to entries_
    if(fd < 0 || events == INVALID_SOCKET){
        return false;
    }
    if(fd > FD_SETSIZE){
        return false;
    }
    for(int i = 0;i<this.entries_.size();i++){
        if(fd == this.entries_[i].fd){
            return false;
        }
    }

    this.entries_.push_back(Entry(fd,events))


    return true;
}

bool Selector::modify(socket_t fd, int events) {
    // TODO: find fd in entries_, update its events mask
    for(int i = 0;i<this.entries_.size();i++){
        if(fd == this.entries_[i].fd){
            this.entries_[i].events = events;
            return true;
        }
    }
    return false;
}

bool Selector::remove(socket_t fd) {
    // TODO: find fd in entries_, erase it
    for(int i = 0;i<this.entries_.size();i++){
        if(fd == this.entries_[i].fd){
            this.entries_.erase(i);
            return true;
        }
    }
    return false;
}

bool Selector::contains(socket_t fd) const {
    // TODO: search entries_ for fd
    for(int i = 0;i<this.entries_.size();i++){
        if(fd == this.entries_[i].fd){
            return true;
        }
    }
    return false;
}

size_t Selector::count() const {
    // TODO: return entries_.size()
    return this.entries_.size();
}

void Selector::clear() {
    entries_.clear()
}

// ── private helpers ─────────────────────────────────────────────────

int Selector::do_select(std::vector<ActiveEvent>& out_events, int timeout_ms) {
    // Steps:
    // 1. Clear out_events
    // 2. Build fd_set for read / write / error from entries_
    //    - Use FD_ZERO + FD_SET macros
    //    - Track nfds = max(fd) + 1 (POSIX; ignored on Windows)
    // 3. Build struct timeval from timeout_ms
    //    - -1 → nullptr (block forever)
    //    -  0 → {0, 0} (poll / immediate return)
    //    - >0 → {sec, usec}
    // 4. Call ::select(nfds, &readfds, &writefds, &errorfds, &tv)
    // 5. If ret > 0, scan every fd in entries_ with FD_ISSET
    //    and push matching ActiveEvent to out_events
    // 6. Return ret (or -1 with errno on error)

    // TODO: implement
    return -1;
}

int Selector::wait(std::vector<ActiveEvent>& out_events, int timeout_ms) {
    return do_select(out_events, timeout_ms);
}

} // namespace select_lab
