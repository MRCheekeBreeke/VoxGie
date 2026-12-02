#pragma once
#include <filesystem>
#include <functional>
#include <future>
#include <string>
namespace voxgie {
struct ServerStart { unsigned port = 0; std::string error; };
// Runs until should_run is false. When ready is supplied, reports the bound port or an error exactly once.
int run_server(unsigned port, const std::filesystem::path& world_path,
               const std::function<bool()>& should_run, std::promise<ServerStart>* ready = nullptr);
}
