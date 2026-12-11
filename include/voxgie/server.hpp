#pragma once
#include <filesystem>
#include <atomic>
#include <functional>
#include <future>
#include <string>
#include <memory>
#include <mutex>
#include <map>
#include <vector>
#include <cstdint>
#include <chrono>
namespace voxgie {
class LocalTransport;
class SecureConfig;
struct ApprovalRequest { std::uint64_t id=0; std::string peer,identity; int decision=0; };
class ApprovalQueue {
    mutable std::mutex mutex_;
    std::map<std::uint64_t,ApprovalRequest> entries_;
    std::uint64_t next_=static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) | 1;
public:
    std::uint64_t add(std::string peer,std::string identity) {
        std::lock_guard lock(mutex_); auto id=next_++;
        entries_.emplace(id,ApprovalRequest{id,std::move(peer),std::move(identity),0});return id;
    }
    bool decide(std::uint64_t id,bool allow) {
        std::lock_guard lock(mutex_);auto it=entries_.find(id);
        if(it==entries_.end() || it->second.decision!=0)return false;
        it->second.decision=allow?1:-1;return true;
    }
    int decision(std::uint64_t id) const {
        std::lock_guard lock(mutex_);auto it=entries_.find(id);return it==entries_.end()?-1:it->second.decision;
    }
    std::vector<ApprovalRequest> pending() const {
        std::lock_guard lock(mutex_);std::vector<ApprovalRequest> out;
        for(const auto& [id,entry]:entries_) if(entry.decision==0) out.push_back(entry);
        return out;
    }
    void remove(std::uint64_t id) {std::lock_guard lock(mutex_);entries_.erase(id);}
};
struct LanControl {
    std::atomic<unsigned> tcp_port{27022}; // 0 lets the OS choose an available port
    std::atomic<unsigned> bound_port{0};
    std::atomic<bool> requested{false};
    std::atomic<bool> encryption{false}, nickname_ownership{false}, require_approval{false}, untrusted_profiles{false};
    ApprovalQueue approvals;
    // Optional filesystem control channel for a headless administrator.
    std::filesystem::path approval_directory;
    std::atomic<bool> allow_nickname_changes{false}, allow_other_nicknames{false};
    // Set before the server thread starts. TLS credentials are never advertised.
    std::shared_ptr<SecureConfig> secure_config;
    std::mutex name_mutex;
    std::string name="VoxGie";
    // 0 closed, 1 open, -1 bind/configuration failure. UDP discovery 27021.
    std::atomic<int> status{0};
};
struct ServerPolicy {
    bool nickname_ownership = false;
    bool allow_nickname_changes = false;
    bool allow_other_nicknames = false;
    bool require_approval = false;
    bool untrusted_profiles = false; // opt-in plaintext, nickname can be impersonated
};
struct ServerStart { unsigned port = 0; std::string error; };
// Runs until should_run is false. When ready is supplied, reports the bound port or an error exactly once.
int run_server(unsigned port, const std::filesystem::path& world_path,
               const std::function<bool()>& should_run, std::promise<ServerStart>* ready = nullptr, LanControl* lan = nullptr, std::shared_ptr<LocalTransport> local = {}, bool enable_log = true, std::shared_ptr<SecureConfig> secure = {}, bool enable_physics = true, ServerPolicy policy = {});
}
