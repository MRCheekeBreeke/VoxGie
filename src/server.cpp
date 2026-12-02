#include "voxgie/protocol.hpp"
#include "voxgie/storage.hpp"
#include "voxgie/server.hpp"
#include <memory>
#include <cmath>
#include <sstream>
#include <cstdint>
#include "voxgie/net.hpp"
#include <charconv>
#include <cerrno>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {
struct Client {
    Socket fd; std::string input, output; bool alive = true; bool read_closed = false;
    std::uint64_t id=0; bool joined=false; double x=0,y=0,z=0;
};
std::string player_request(Client& client, const std::vector<Client>& clients, const std::string& line, std::uint64_t& next_id) {
    std::istringstream in(line); std::string cmd,extra; in >> cmd;
    if (cmd=="JOIN") {
        if (in >> extra) return "ERR arguments\n";
        if (client.joined) return "ERR joined\n";
        client.joined=true; client.id=next_id++;
        client.x=8.0+double((client.id % 8)*10); client.y=40.0; client.z=8.0+double(((client.id / 8)%8)*10);
        return "OK " + std::to_string(client.id) + " " + std::to_string(client.x) + " " + std::to_string(client.y) + " " + std::to_string(client.z) + "\n";
    }
    if (cmd!="STATE") return {};
    double x,y,z;
    if (!(in>>x>>y>>z) || (in>>extra) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return "ERR arguments\n";
    if (!client.joined) return "ERR join\n";
    if (x < -512 || x >= 512 || z < -512 || z >= 512 || y < -double(voxgie::vertical_coordinate_limit) || y >= double(voxgie::vertical_coordinate_limit)) return "ERR range\n";
    client.x=x; client.y=y; client.z=z;
    std::string body; unsigned count=0;
    for (const auto& other:clients) if (other.joined && other.alive && !other.read_closed && other.id!=client.id) {
        ++count;
        body += " " + std::to_string(other.id) + " " + std::to_string(other.x) + " " + std::to_string(other.y) + " " + std::to_string(other.z);
    }
    return "OK " + std::to_string(count) + body + "\n";
}
constexpr std::size_t max_clients = 32, max_line = 256, max_output = 65536;
}
int voxgie::run_server(unsigned port, const std::filesystem::path& world_path,
                       const std::function<bool()>& should_run, std::promise<ServerStart>* ready) {
    auto fail = [&](const std::string& message) {
        std::cerr << message << std::endl;
        if (ready) { ready->set_value({0,message}); ready=nullptr; }
        return 1;
    };
    voxgie::World world;
    std::unique_ptr<voxgie::Storage> storage;
    try {
        storage = std::make_unique<voxgie::Storage>(world_path);
        storage->load(world);
    } catch (const std::exception& e) { return fail(std::string("World load failed: ")+e.what()); }
    NetRuntime net; if (!net.ok) return fail("Socket initialization failed");
    Socket listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener == invalid_socket) return fail("Socket creation failed");
    int yes = 1; setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
    sockaddr_in addr{}; addr.sin_family = AF_INET; addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // Prototype has no authentication: local access only.
    if (bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 || listen(listener, 32) < 0 || !net_nonblocking(listener)) {
        net_close(listener); return fail("Server bind/listen failed");
    }
    NetSockLen addrlen=sizeof(addr);
    if (getsockname(listener,reinterpret_cast<sockaddr*>(&addr),&addrlen)!=0) { net_close(listener); return fail("Server address query failed"); }
    port=ntohs(addr.sin_port);
    std::cout << "VoxGie server on 127.0.0.1:" << port << " world: " << storage->path() << std::endl;
    if (ready) { ready->set_value({port,{}}); ready=nullptr; }
    std::vector<Client> clients;
    std::uint64_t next_id=0;
    int result=0;
    while (should_run()) {
        std::vector<NetPoll> fds{{listener, POLLIN, 0}};
        for (const auto& c : clients) fds.push_back({c.fd, static_cast<short>((c.read_closed ? 0 : POLLIN) | (!c.output.empty() ? POLLOUT : 0)), 0});
        int ready = net_poll(fds.data(), fds.size(), 250);
        if (ready < 0) { if (net_retry(net_error())) continue; std::perror("poll"); result=1; break; }
        const auto existing = clients.size();
        for (std::size_t i = 0; i < existing; ++i) {
            auto& c = clients[i]; auto events = fds[i + 1].revents;
            if (events & (POLLERR | POLLNVAL)) { c.alive = false; continue; }
            if (!c.read_closed && (events & (POLLIN | POLLHUP))) {
                char buf[4096]; auto n = recv(c.fd, buf, sizeof(buf), 0);
                if (n == 0) c.read_closed = true;
                else if (n < 0 && !net_retry(net_error())) c.alive = false;
                else if (n > 0) {
                    for (decltype(n) j = 0; j < n && c.alive; ++j) {
                        if (buf[j] == '\n') {
                            if (!c.input.empty() && c.input.back() == '\r') c.input.pop_back();
                            auto response=player_request(c, clients, c.input, next_id);
                            c.output += response.empty() ? voxgie::handle_request(world, c.input, storage.get()) : response;
                            c.input.clear();
                            if (c.output.size() > max_output) c.alive = false;
                        } else {
                            c.input += buf[j];
                            if (c.input.size() > max_line) c.alive = false;
                        }
                    }
                }
            }
            if (c.alive && (events & POLLOUT) && !c.output.empty()) {
                auto n = send(c.fd, c.output.data(), c.output.size(), 0);
                if (n > 0) c.output.erase(0, static_cast<std::size_t>(n));
                else if (n < 0 && !net_retry(net_error())) c.alive = false;
            }
            if (c.read_closed && c.output.empty()) c.alive = false;
        }
        for (auto it = clients.begin(); it != clients.end();) {
            if (!it->alive) { net_close(it->fd); it = clients.erase(it); } else ++it;
        }
        if (fds[0].revents & POLLIN) {
            Socket fd = accept(listener, nullptr, nullptr);
            if (fd != invalid_socket) {
                if (clients.size() >= max_clients || !net_nonblocking(fd)) net_close(fd);
                else clients.push_back({fd, {}, {}, true, false});
            }
        }
    }
    for (auto& c : clients) net_close(c.fd);
    net_close(listener);
    return result;
}
