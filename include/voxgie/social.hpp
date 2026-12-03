#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
namespace voxgie {
constexpr std::size_t social_nick_bytes=48, social_chat_bytes=96, social_history=64;
struct SocialPlayer {std::uint64_t id=0;std::string nickname;int ping=-1;};
struct SocialMessage {std::uint64_t sequence=0,id=0;std::string nickname,text;};
struct SocialSnapshot {std::uint64_t cursor=0;bool reset=false;std::vector<SocialPlayer> players;std::vector<SocialMessage> messages;};
// Restrict input to the glyphs we can actually display: ASCII plus Russian.
bool valid_nickname(std::string_view text);
bool valid_chat(std::string_view text);
std::string social_nickname_key(std::string_view text);
std::string social_hex(std::string_view text);
bool social_unhex(std::string_view hex,std::string& result,std::size_t limit);
bool parse_social_poll(std::string_view line,std::uint64_t previous,SocialSnapshot& result);
}
