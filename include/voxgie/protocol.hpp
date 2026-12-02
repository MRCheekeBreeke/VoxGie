#pragma once
#include "voxgie/world.hpp"
#include <string>
#include <string_view>
namespace voxgie {
// One request and one response per line. The transport enforces request-size limits.
class Storage;
std::string handle_request(World& world, std::string_view line, Storage* storage = nullptr, bool include_body_view = true);
}
