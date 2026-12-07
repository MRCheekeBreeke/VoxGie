#pragma once
#include <filesystem>
#include <atomic>
#include <functional>
#include <future>
#include <string>
#include <memory>
namespace voxgie {
class LocalTransport;
class SecureConfig;
struct LanControl {
    unsigned tcp_port=27022; // configure before starting the server thread
    std::atomic<bool> requested{false};
    // 0 closed, 1 open, -1 bind failure. TCP 27022, UDP discovery 27021.
    std::atomic<int> status{0};
};
struct ServerStart { unsigned port = 0; std::string error; };
// Runs until should_run is false. When ready is supplied, reports the bound port or an error exactly once.
int run_server(unsigned port, const std::filesystem::path& world_path,
               const std::function<bool()>& should_run, std::promise<ServerStart>* ready = nullptr, LanControl* lan = nullptr, std::shared_ptr<LocalTransport> local = {}, bool enable_log = true, std::shared_ptr<SecureConfig> secure = {}, bool enable_physics = true);
}
