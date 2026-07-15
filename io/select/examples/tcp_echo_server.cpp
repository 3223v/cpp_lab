// ====================================================================
// tcp_echo_server — demonstrates Selector with a multi-client TCP
// echo server (receives data, sends it back verbatim).
//
// Usage:
//   1. Build and run: ./tcp_echo_server [port]
//   2. Connect with:   nc localhost <port>
//   3. Type lines and see them echoed back.
//   4. Ctrl-C to stop.
//
// This example is POSIX-only (uses BSD sockets + fork-less single
// threaded event loop).  A Windows port would use winsock2 startup
// and closesocket(), but select() usage is the same.
// ====================================================================

#ifndef PLATFORM_WINDOWS

#include "select/selector.h"

#include <iostream>
#include <cstring>
#include <csignal>
#include <string>
#include <vector>
#include <unordered_map>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

// ── helpers ─────────────────────────────────────────────────────────
static constexpr int  DEFAULT_PORT = 8080;
static constexpr int  BACKLOG      = 16;
static constexpr int  BUFSIZE      = 4096;

static volatile bool g_running = true;

extern "C" void handle_sigint(int) { g_running = false; }

static int create_listen_socket(int port) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        std::perror("socket");
        return -1;
    }

    // allow immediate rebind
    int opt = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port        = htons(static_cast<uint16_t>(port));

    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::perror("bind");
        ::close(fd);
        return -1;
    }

    if (::listen(fd, BACKLOG) < 0) {
        std::perror("listen");
        ::close(fd);
        return -1;
    }

    std::cout << "[server] listening on 0.0.0.0:" << port << "\n";
    return fd;
}

// ── main ────────────────────────────────────────────────────────────
int main(int argc, char* argv[]) {
    int port = (argc > 1) ? std::stoi(argv[1]) : DEFAULT_PORT;

    std::signal(SIGINT, handle_sigint);
    std::signal(SIGTERM, handle_sigint);

    int listen_fd = create_listen_socket(port);
    if (listen_fd < 0) return 1;

    select_lab::Selector sel;

    // TODO after implementing Selector::add:
    // sel.add(listen_fd, static_cast<int>(select_lab::Selector::Event::READ));
    (void)sel;

    std::cout << "[server] started. Press Ctrl-C to stop.\n";

    // ── event loop ────────────────────────────────────────────────
    while (g_running) {
        std::vector<select_lab::Selector::ActiveEvent> events;

        // TODO after implementing Selector::wait:
        // int n = sel.wait(events, 1000);  // 1 s timeout
        //
        // for (auto& ev : events) {
        //     if (ev.fd == listen_fd) {
        //         // ---- new connection ----
        //         struct sockaddr_in cli_addr{};
        //         socklen_t cli_len = sizeof(cli_addr);
        //         int cli_fd = ::accept(listen_fd,
        //                               reinterpret_cast<struct sockaddr*>(&cli_addr),
        //                               &cli_len);
        //         if (cli_fd < 0) continue;
        //         std::cout << "[server] client " << cli_fd
        //                   << " connected from " << inet_ntoa(cli_addr.sin_addr)
        //                   << ":" << ntohs(cli_addr.sin_port) << "\n";
        //         sel.add(cli_fd, static_cast<int>(select_lab::Selector::Event::READ));
        //     } else {
        //         // ---- client data ----
        //         char buf[BUFSIZE];
        //         ssize_t nread = ::read(ev.fd, buf, sizeof(buf));
        //         if (nread <= 0) {
        //             std::cout << "[server] client " << ev.fd << " disconnected\n";
        //             sel.remove(ev.fd);
        //             ::close(ev.fd);
        //         } else {
        //             ::write(ev.fd, buf, static_cast<size_t>(nread)); // echo
        //         }
        //     }
        // }
    }

    std::cout << "\n[server] shutting down.\n";
    ::close(listen_fd);
    return 0;
}

#else  // PLATFORM_WINDOWS
#include <cstdio>
int main() {
    std::printf("tcp_echo_server is POSIX-only. Implement a winsock version!\n");
    return 0;
}
#endif
