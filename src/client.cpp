#include "voxgie/net.hpp"
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc > 3) { std::cerr << "Usage: voxgie_client [host] [port]\n"; return 1; }
    const char* host = argc > 1 ? argv[1] : "127.0.0.1";
    const char* port = argc > 2 ? argv[2] : "27020";
    NetRuntime net; if (!net.ok) { std::cerr << "Socket initialization failed\n"; return 1; }
    addrinfo hints{}; hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    int result = getaddrinfo(host, port, &hints, &addresses);
    if (result != 0) { std::cerr << gai_strerror(result) << '\n'; return 1; }
    Socket fd = invalid_socket;
    for (auto* a = addresses; a; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd != invalid_socket && connect(fd, a->ai_addr, a->ai_addrlen) == 0) break;
        if (fd != invalid_socket) net_close(fd);
        fd = invalid_socket;
    }
    freeaddrinfo(addresses);
    if (fd == invalid_socket) { std::perror("connect"); return 1; }
    std::cerr << "Connected. Commands: HELLO, GET x y z, SET x y z material, CHUNK x y z, STATS; Ctrl-D to exit.\n";
    std::string line, pending;
    while (std::getline(std::cin, line)) {
        if (line.size() > 256) { std::cerr << "Request too long (max 256 bytes)\n"; continue; }
        line += '\n'; std::size_t sent = 0;
        while (sent < line.size()) {
            auto n = send(fd, line.data() + sent, line.size() - sent, 0);
            if (n <= 0) { std::cerr << "Connection lost\n"; net_close(fd); return 1; }
            sent += static_cast<std::size_t>(n);
        }
        while (pending.find('\n') == std::string::npos) {
            char buf[4096]; auto n = recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) { std::cerr << "Connection lost\n"; net_close(fd); return 1; }
            pending.append(buf, static_cast<std::size_t>(n));
            if (pending.size() > 65536) { std::cerr << "Response too long\n"; net_close(fd); return 1; }
        }
        auto end = pending.find('\n');
        std::cout << pending.substr(0, end) << std::endl;
        pending.erase(0, end + 1);
    }
    net_close(fd);
}
