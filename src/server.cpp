// A small single-threaded HTTP server for the live viewer (POSIX sockets).
//   GET /        the page
//   GET /events  Server-Sent Events: one JSON frame at about 30 Hz
//   GET /set?k=v change the load, damage, noise or geometry error
// It listens on 127.0.0.1 only. Heap use here is fine: this is not the
// per-frame pipeline, it only reports what the pipeline computed.
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "geoedge/cli.hpp"
#include "geoedge/experiment.hpp"
#include "geoedge/viewer_world.hpp"

namespace geoedge {
namespace {

using namespace viewer;


struct Client {
    int fd = -1;
    std::string in, out;
    bool stream = false;  // subscribed to /events
    bool closing = false; // close once `out` is sent
    int age = 0;          // ticks spent without completing a request
};

void set_nonblocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }

// Returns false if the connection is finished or broken.
bool flush(Client& c) {
    while (!c.out.empty()) {
        const ssize_t n = send(c.fd, c.out.data(), c.out.size(), 0);
        if (n > 0) c.out.erase(0, static_cast<std::size_t>(n));
        else return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
    }
    return !c.closing;
}

void respond(Client& c, const char* status, const char* type, const std::string& body) {
    c.out = std::string("HTTP/1.1 ") + status + "\r\nContent-Type: " + type +
            "\r\nContent-Length: " + std::to_string(body.size()) +
            "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n" + body;
    c.closing = true;
}

bool read_file(const std::string& path, std::string& out) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[8192];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    std::fclose(f);
    return true;
}


void handle(Client& c, World& world, const std::string& web, int port) {
    const std::size_t line_end = c.in.find("\r\n");
    const std::string line = c.in.substr(0, line_end);
    // Only answer to our own local names (blocks DNS-rebinding tricks).
    const std::string p = std::to_string(port);
    if (c.in.find("Host: 127.0.0.1:" + p) == std::string::npos && c.in.find("Host: localhost:" + p) == std::string::npos)
        return respond(c, "403 Forbidden", "text/plain", "forbidden\n");
    if (line.compare(0, 4, "GET ") != 0) return respond(c, "405 Method Not Allowed", "text/plain", "GET only\n");
    const std::string target = line.substr(4, line.find(' ', 4) - 4);
    if (target == "/") {
        std::string page;
        if (read_file(web, page)) return respond(c, "200 OK", "text/html; charset=utf-8", page);
        return respond(c, "404 Not Found", "text/plain", "web/index.html not found\n");
    }
    if (target == "/mesh") return respond(c, "200 OK", "application/json", world.mesh_json());
    if (target == "/events") {
        c.out = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\n\r\n";
        c.stream = true;
        return;
    }
    if (target.compare(0, 5, "/set?") == 0) {
        world.apply(parse_query(target.substr(5), world.params));
        return respond(c, "200 OK", "text/plain", "ok\n");
    }
    respond(c, "404 Not Found", "text/plain", "not found\n");
}

}  // namespace

int cmd_serve(int port, const std::string& argv0) {
    if (port <= 0 || port > 65535) {
        std::fprintf(stderr, "bad port\n");
        return 2;
    }
    std::signal(SIGPIPE, SIG_IGN);

    const std::size_t slash = argv0.find_last_of('/');
    std::string web = (slash == std::string::npos ? std::string(".") : argv0.substr(0, slash)) + "/../web/index.html";
    std::string probe;
    if (!read_file(web, probe)) web = "web/index.html";
    if (!read_file(web, probe)) {
        std::fprintf(stderr, "cannot find web/index.html; run from the project folder\n");
        return 1;
    }

    const int server = socket(AF_INET, SOCK_STREAM, 0);
    if (server < 0) {
        std::perror("socket");
        return 1;
    }
    const int yes = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(server, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || listen(server, 16) != 0) {
        std::perror("cannot listen (try another port: geoedge serve 8090)");
        close(server);
        return 1;
    }
    set_nonblocking(server);
    std::printf("GeoEdge viewer: http://127.0.0.1:%d   (Ctrl-C to stop)\n", port);
    std::fflush(stdout);

    World world;
    std::vector<Client> clients;
    using Clock = std::chrono::steady_clock;
    constexpr auto kTick = std::chrono::milliseconds(33);
    auto next = Clock::now();
    double t = 0;

    for (;;) {
        std::vector<pollfd> fds{{server, POLLIN, 0}};
        for (const Client& c : clients)
            fds.push_back({c.fd, static_cast<short>(POLLIN | (c.out.empty() ? 0 : POLLOUT)), 0});
        const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(next - Clock::now()).count();
        if (poll(fds.data(), static_cast<nfds_t>(fds.size()), static_cast<int>(std::max<long long>(0, wait))) < 0 &&
            errno != EINTR) {
            std::perror("poll");
            return 1;
        }

        std::vector<bool> dead(clients.size(), false);
        for (std::size_t i = 0; i < clients.size(); ++i) {
            Client& c = clients[i];
            const short ev = fds[i + 1].revents;
            if (ev & (POLLIN | POLLHUP | POLLERR)) {
                char buf[2048];
                const ssize_t n = recv(c.fd, buf, sizeof buf, 0);
                if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                    dead[i] = true;
                } else if (n > 0 && !c.stream && !c.closing) {
                    c.in.append(buf, static_cast<std::size_t>(n));
                    if (c.in.size() > 8192) dead[i] = true;
                    else if (c.in.find("\r\n\r\n") != std::string::npos) handle(c, world, web, port);
                }
            }
            if (!dead[i] && !c.out.empty()) dead[i] = !flush(c);
        }

        if (Clock::now() >= next) {
            next = std::max(next + kTick, Clock::now());
            const bool watching = std::any_of(clients.begin(), clients.end(), [](const Client& c) { return c.stream; });
            if (watching) {
                const std::string frame = "data: " + world.step(t) + "\n\n";
                t += 1.0 / 30.0;
                for (std::size_t i = 0; i < clients.size(); ++i) {
                    Client& c = clients[i];
                    // A slow browser drops frames instead of queueing them.
                    if (!dead[i] && c.stream && c.out.empty()) {
                        c.out = frame;
                        dead[i] = !flush(c);
                    }
                }
            }
            for (std::size_t i = 0; i < clients.size(); ++i)
                if (!clients[i].stream && ++clients[i].age > 150) dead[i] = true;  // about 5 s
        }

        for (std::size_t i = clients.size(); i-- > 0;)
            if (dead[i]) {
                close(clients[i].fd);
                clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(i));
            }

        if (fds[0].revents & POLLIN) {
            const int fd = accept(server, nullptr, nullptr);
            if (fd >= 0) {
                if (clients.size() >= 16) {
                    close(fd);
                } else {
                    set_nonblocking(fd);
                    Client c;
                    c.fd = fd;
                    clients.push_back(c);
                }
            }
        }
    }
}

}  // namespace geoedge
