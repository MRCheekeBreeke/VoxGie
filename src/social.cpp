#include "voxgie/social.hpp"
#include <algorithm>
#include <charconv>
#include <sstream>
#include <unordered_set>
namespace voxgie {
namespace {
bool supported(std::string_view text,bool nick) {
    if(text.empty() || text.size()>(nick?social_nick_bytes:social_chat_bytes))return false;
    std::size_t chars=0;bool visible=false;
    for(std::size_t i=0;i<text.size();) {
        auto c=static_cast<unsigned char>(text[i]);
        if(c<128) {
            if(nick) {if(!((c>='A'&&c<='Z') || (c>='a'&&c<='z') || (c>='0'&&c<='9') || c=='_' || c=='-'))return false;}
            else if(c<32 || c>126)return false;
            visible|=c!=' ';++i;
        } else {
            if(i+1>=text.size() || (c!=0xd0 && c!=0xd1))return false;
            auto d=static_cast<unsigned char>(text[i+1]);
            unsigned cp=((c&31u)<<6)|(d&63u);
            if((d&0xc0)!=0x80 || !((cp>=0x410 && cp<=0x44f) || cp==0x401 || cp==0x451))return false;
            i+=2;visible=true;
        }
        if(++chars>(nick?16u:96u))return false;
    }
    return visible;
}
template<class T> bool number(const std::string& s,T& value) {
    if(s.empty() || s[0]=='+' || s[0]=='-')return false;
    auto [p,ec]=std::from_chars(s.data(),s.data()+s.size(),value);return ec==std::errc{} && p==s.data()+s.size();
}
}
bool valid_nickname(std::string_view s) {return supported(s,true);}
bool valid_chat(std::string_view s) {return supported(s,false);}
std::string social_nickname_key(std::string_view text) {
    std::string out;
    for(std::size_t i=0;i<text.size();) {
        auto c=static_cast<unsigned char>(text[i++]);
        if(c<128) {out+=static_cast<char>(c>='a' && c<='z'?c-32:c);continue;}
        if(i>=text.size())break;
        auto d=static_cast<unsigned char>(text[i++]);
        unsigned cp=((c&31u)<<6)|(d&63u);
        if(cp>=0x430 && cp<=0x44f)cp-=0x20;else if(cp==0x451)cp=0x401;
        out+=static_cast<char>(0xc0|(cp>>6));out+=static_cast<char>(0x80|(cp&63));
    }
    return out;
}
std::string social_hex(std::string_view text) {constexpr char h[]="0123456789abcdef";std::string out;out.reserve(text.size()*2);for(unsigned char c:text){out+=h[c>>4];out+=h[c&15];}return out;}
bool social_unhex(std::string_view hex,std::string& result,std::size_t limit) {
    if(hex.size()%2 || hex.size()/2>limit)return false;
    auto digit=[](char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};
    std::string tmp;tmp.reserve(hex.size()/2);
    for(std::size_t i=0;i<hex.size();i+=2){int a=digit(hex[i]),b=digit(hex[i+1]);if(a<0||b<0)return false;tmp+=char(a*16+b);}
    result=std::move(tmp);return true;
}
bool parse_social_poll(std::string_view line,std::uint64_t previous,SocialSnapshot& result) {
    if(line.size()>65536)return false;
    std::istringstream in{std::string(line)};std::string tag,head,reset,count,extra;
    SocialSnapshot out;unsigned flag=0,n=0;
    if(!(in>>tag>>head>>reset>>count) || tag!="OK" || !number(head,out.cursor) || out.cursor<previous || !number(reset,flag) || flag>1 || !number(count,n) || n>32)return false;
    out.reset=flag;std::unordered_set<std::uint64_t> ids;std::unordered_set<std::string> names;
    for(unsigned i=0;i<n;++i) {
        std::string id,name,ping;SocialPlayer p;unsigned latency=0;
        if(!(in>>id>>name>>ping) || !number(id,p.id) || !ids.insert(p.id).second || !social_unhex(name,p.nickname,social_nick_bytes) || !valid_nickname(p.nickname) || !names.insert(social_nickname_key(p.nickname)).second)return false;
        if(ping=="-1")p.ping=-1;else {if(!number(ping,latency) || latency>60000)return false;p.ping=static_cast<int>(latency);}
        out.players.push_back(std::move(p));
    }
    if(!(in>>count) || !number(count,n) || n>social_history)return false;
    std::uint64_t last=previous;
    for(unsigned i=0;i<n;++i) {
        std::string seq,id,name,text;SocialMessage m;
        if(!(in>>seq>>id>>name>>text) || !number(seq,m.sequence) || m.sequence<=last || m.sequence>out.cursor || !number(id,m.id) || !social_unhex(name,m.nickname,social_nick_bytes) || !valid_nickname(m.nickname) || !social_unhex(text,m.text,social_chat_bytes) || !valid_chat(m.text))return false;
        last=m.sequence;out.messages.push_back(std::move(m));
    }
    if((in>>extra) || (out.cursor>previous && last!=out.cursor))return false;
    result=std::move(out);return true;
}
}
