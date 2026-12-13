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

namespace geoedge {
namespace {

constexpr double kDrawRadius = 0.024;  // rod drawn 3x thicker than it is
constexpr int kSides = 16;
constexpr int kHelixSamples = 6;  // per segment, so the drawn helix is smooth

struct Params {
    double autoload = 1, force = 45, direction = -90, torque = 3;
    double damage_pos = 0.35, severity = 0.30, noise_ue = 5, temp_ue = 0, weight = 0;
    double flaw = 0;
};

struct Field {
    const char* name;
    double Params::*member;
    double lo, hi;
};
constexpr Field kFields[] = {
    {"autoload", &Params::autoload, 0, 1},       {"force", &Params::force, 0, 90},
    {"direction", &Params::direction, -180, 180}, {"torque", &Params::torque, -20, 20},
    {"damage_pos", &Params::damage_pos, 0.02, 0.98}, {"severity", &Params::severity, 0, 0.7},
    {"noise_ue", &Params::noise_ue, 0, 300},     {"temp_ue", &Params::temp_ue, -300, 300},
    {"weight", &Params::weight, 0, 100},         {"flaw", &Params::flaw, 0, static_cast<int>(Flaw::Count) - 1},
};

void append(std::string& s, const char* key, const std::vector<double>& v, int decimals) {
    s += '"';
    s += key;
    s += "\":[";
    char buf[32];
    for (std::size_t i = 0; i < v.size(); ++i) {
        std::snprintf(buf, sizeof buf, "%s%.*f", i ? "," : "", decimals, v[i]);
        s += buf;
    }
    s += "],";
}

void push(std::vector<double>& v, const Vec3& p, double scale) {
    v.push_back(p.x * scale);
    v.push_back(p.y * scale);
    v.push_back(p.z * scale);
}

class World {
public:
    World() { rebuild(); }

    Params params;

    // Call after params change.
    void apply(const Params& next) {
        const bool new_model = next.flaw != params.flaw || next.noise_ue != params.noise_ue;
        const bool new_damage = next.damage_pos != params.damage_pos || next.severity != params.severity ||
                                next.temp_ue != params.temp_ue || next.weight != params.weight;
        params = next;
        if (new_model) rebuild();
        else if (new_damage) det_->reset();
    }

    std::string mesh_json() const {
        std::string s = "{\"segments\":" + std::to_string(kN) + ",\"sides\":" + std::to_string(kSides) + ",\"index\":[";
        for (std::size_t i = 0; i < mesh_->index.size(); ++i) s += (i ? "," : "") + std::to_string(mesh_->index[i]);
        return s + "]}";
    }

    std::string step(double t) {
        Scene& sc = sim_->scene();
        sc.damage = {params.damage_pos, 0.08, params.severity};
        sc.noise_sigma = params.noise_ue * 1e-6;
        sc.temperature = params.temp_ue * 1e-6;
        sc.self_weight = params.weight;

        Load load;
        if (params.autoload >= 0.5) {
            load = moving_load(t);
        } else {
            const double a = params.direction * kPi / 180;
            load = {{params.force * std::cos(a), params.force * std::sin(a), 0}, {0, 0, params.torque}};
        }
        const bool solved = sim_->solve(load) >= 0;
        if (!solved) sim_->reset();
        sim_->measure(rng_, eps_);

        // Only this block is "the pipeline"; it is what gets timed.
        const auto t0 = std::chrono::steady_clock::now();
        rec_->update(eps_);
        const Detection d = det_->update(*rec_);
        mesh_->update(rec_->node_position(), rec_->node_frame(), kDrawRadius);
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();

        const Errors e = shape_errors(*sim_, *rec_);
        std::vector<double> verts, truth, nodes, fibers, helix, loss, strain;
        for (const Vec3& v : mesh_->vertex) push(verts, v, 1000);
        for (int k = 0; k <= kN; ++k) {
            push(truth, sim_->node_position(k), 1000);
            push(nodes, rec_->node_position()[static_cast<std::size_t>(k)], 1000);
        }
        draw_fibers(fibers, helix);
        for (double v : det_->loss_profile()) loss.push_back(v);
        for (std::size_t f = 0; f < kFibers; ++f)
            for (std::size_t k = 0; k < kN; ++k) strain.push_back(eps_[k][f] * 1e6);

        std::string s = "{";
        append(s, "verts", verts, 1);
        append(s, "truth", truth, 1);
        append(s, "nodes", nodes, 1);
        append(s, "fibers", fibers, 1);
        append(s, "helix", helix, 1);
        append(s, "loss", loss, 3);
        append(s, "strain", strain, 0);
        char buf[512];
        std::snprintf(buf, sizeof buf,
                      "\"tip_mm\":%.3f,\"rms_mm\":%.3f,\"ang_deg\":%.3f,\"latency_us\":%.1f,\"solved\":%s,"
                      "\"found\":%s,\"found_pos\":%.4f,\"found_loss\":%.3f,\"damage_pos\":%.3f,\"severity\":%.2f,"
                      "\"load\":[%.1f,%.1f,%.2f]}",
                      e.tip_mm, e.rms_mm, e.tip_angle_deg, us, solved ? "true" : "false", d.found ? "true" : "false",
                      d.position, d.loss, params.damage_pos, params.severity, load.force.x, load.force.y, load.moment.z);
        return s + buf;
    }

private:
    void rebuild() {
        const Scene sc;
        rec_ = std::make_unique<Reconstructor<kN>>(sc.length,
                                                  options_for(static_cast<Flaw>(static_cast<int>(params.flaw)), sc.layout));
        DetectorConfig cfg;
        cfg.noise_sigma = std::max(params.noise_ue * 1e-6, 1e-6);
        det_ = std::make_unique<DamageDetector<kN>>(sc.stiffness, cfg);
        det_->prepare(*rec_);
    }

    // Fiber paths on the drawn surface, following the reconstructed frames.
    void draw_fibers(std::vector<double>& straight, std::vector<double>& helix) const {
        const FiberLayout f = sim_->scene().layout;
        const double r = kDrawRadius * 1.04, h = rec_->segment_length();
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t k = 0; k <= kN; ++k)
                push(straight,
                     rec_->node_position()[k] +
                         rec_->node_frame()[k] * Vec3{r * std::cos(f.theta[i]), r * std::sin(f.theta[i]), 0},
                     1000);
        for (std::size_t k = 0; k < kN; ++k) {
            const Mat3& R = rec_->node_frame()[k];
            const Vec3 phi = rec_->curvature()[k] * h;
            for (int j = 0; j < kHelixSamples; ++j) {
                const double t = static_cast<double>(j) / kHelixSamples;
                const Vec3 p = rec_->node_position()[k] + (R * (left_jacobian(phi * t) * Vec3{0, 0, 1})) * (h * t);
                const double a = f.helix_theta0 + f.helix_rate * (static_cast<double>(k) + t) * h;
                push(helix, p + (R * exp_so3(phi * t)) * Vec3{r * std::cos(a), r * std::sin(a), 0}, 1000);
            }
        }
    }

    std::unique_ptr<BeamSim<kN>> sim_ = std::make_unique<BeamSim<kN>>(Scene{});
    std::unique_ptr<Reconstructor<kN>> rec_;
    std::unique_ptr<DamageDetector<kN>> det_;
    std::unique_ptr<TubeMesh<kN, kSides>> mesh_ = std::make_unique<TubeMesh<kN, kSides>>();
    std::array<Strain4, kN> eps_{};
    Rng rng_{1};
};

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

Params parse_query(const std::string& query, Params p) {
    std::size_t at = 0;
    while (at < query.size()) {
        std::size_t end = query.find('&', at);
        if (end == std::string::npos) end = query.size();
        const std::string pair = query.substr(at, end - at);
        const std::size_t eq = pair.find('=');
        if (eq != std::string::npos) {
            const std::string key = pair.substr(0, eq), val = pair.substr(eq + 1);
            char* stop = nullptr;
            const double v = std::strtod(val.c_str(), &stop);
            if (stop != val.c_str() && *stop == '\0' && std::isfinite(v))
                for (const Field& f : kFields)
                    if (key == f.name) p.*(f.member) = std::clamp(v, f.lo, f.hi);
        }
        at = end + 1;
    }
    p.flaw = std::floor(p.flaw);
    return p;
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
