#pragma once
#include "voxgie/secure_transport.hpp"
#include "voxgie/social.hpp"
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace voxgie {
// Persistent ownership is meaningful only for individually authenticated clients.
// A corrupt registry is an error, never an empty registry that anyone can claim.
class NicknameRegistry {
    using Map = std::map<std::string,std::string>;
    std::filesystem::path file_;
    Map first_, owner_;
    bool ready_ = false;
    static constexpr std::size_t limit = 4096;
    bool persist(const Map& first,const Map& owner) const {
        std::error_code ec;
        std::filesystem::create_directories(file_.parent_path(),ec);
        if(ec) return false;
        auto tmp=file_; tmp += ".tmp";
        {
            std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
            if(!out) return false;
            out << "VOXGIE_NICKNAMES_V1\n";
            for(const auto& [id,nick]:first) out << "I " << social_hex(id) << ' ' << social_hex(nick) << '\n';
            for(const auto& [nick,id]:owner) out << "N " << social_hex(nick) << ' ' << social_hex(id) << '\n';
            out.flush();
            if(!out) {out.close();std::filesystem::remove(tmp,ec);return false;}
        }
#ifdef _WIN32
        if(!MoveFileExW(tmp.c_str(),file_.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
            std::filesystem::remove(tmp,ec); return false;
        }
#else
        std::filesystem::rename(tmp,file_,ec);
        if(ec) {std::filesystem::remove(tmp,ec);return false;}
#endif
        return true;
    }
public:
    explicit NicknameRegistry(const std::filesystem::path& world):file_(world/"nicknames.v1") {}
    bool load() {
        ready_=false;first_.clear();owner_.clear();
        std::error_code ec;
        bool exists=std::filesystem::exists(file_,ec);
        if(ec) return false;
        if(!exists) {ready_=true;return true;}
        auto size=std::filesystem::file_size(file_,ec);
        if(ec || size>1024*1024) return false;
        std::ifstream in(file_,std::ios::binary);
        std::string header,line;
        if(!std::getline(in,header) || header!="VOXGIE_NICKNAMES_V1") return false;
        Map first,owner;
        while(std::getline(in,line)) {
            std::istringstream row(line);std::string type,a,b,extra,left,right;
            if(!(row>>type>>a>>b) || (row>>extra) || !social_unhex(a,left,social_nick_bytes) || !social_unhex(b,right,social_nick_bytes)) return false;
            if(type=="I") {
                if(!valid_secure_identity(left) || !valid_nickname(right) || social_nickname_key(left)!=left || social_nickname_key(right)!=right || !first.emplace(left,right).second) return false;
            } else if(type=="N") {
                if(!valid_nickname(left) || !valid_secure_identity(right) || social_nickname_key(left)!=left || social_nickname_key(right)!=right || !owner.emplace(left,right).second) return false;
            } else return false;
            if(first.size()>limit || owner.size()>limit) return false;
        }
        if(in.bad()) return false;
        for(const auto& [id,nick]:first) if(!owner.contains(nick)) return false;
        for(const auto& [nick,id]:owner) if(!first.contains(id)) return false;
        first_=std::move(first);owner_=std::move(owner);ready_=true;return true;
    }
    // Empty string means success; other values are stable protocol error codes.
    std::string admit(std::string_view identity,std::string_view nickname,bool allow_changes,bool allow_other_names) {
        if(!ready_) return "nickname_store";
        if(!valid_secure_identity(identity) || !valid_nickname(nickname)) return "nickname";
        const auto id=social_nickname_key(identity), nick=social_nickname_key(nickname);
        auto fi=first_.find(id); auto ni=owner_.find(nick);
        if(fi!=first_.end() && fi->second!=nick && !allow_changes) return "nickname_locked";
        if(ni!=owner_.end() && ni->second!=id && !allow_other_names) return "nickname_owned";
        if(fi!=first_.end() && ni!=owner_.end()) return {};
        if((fi==first_.end() && first_.size()>=limit) || (ni==owner_.end() && owner_.size()>=limit)) return "nickname_capacity";
        auto first=first_,owner=owner_;
        first.try_emplace(id,nick);owner.try_emplace(nick,id);
        if(!persist(first,owner)) return "nickname_store";
        first_=std::move(first);owner_=std::move(owner);return {};
    }
};
}
