#include "voxgie/social.hpp"
#include <algorithm>
#include <charconv>
#include <sstream>
#include <unordered_set>
namespace voxgie {
namespace {
bool is_supported_latin1_letter(unsigned cp) noexcept {
    switch (cp) {
        case 0x00DF: // ß
        case 0x00C4: case 0x00D6: case 0x00DC: case 0x00E4: case 0x00F6: case 0x00FC: // ÄÖÜäöü
        case 0x00CB: case 0x00CF: case 0x00EB: case 0x00EF:
        case 0x00C1: case 0x00C9: case 0x00CD: case 0x00D3: case 0x00DA: case 0x00DD: // ÁÉÍÓÚÝ
        case 0x00E1: case 0x00E9: case 0x00ED: case 0x00F3: case 0x00FA: case 0x00FD:
        case 0x00C0: case 0x00C8: case 0x00CC: case 0x00D2: case 0x00D9:
        case 0x00E0: case 0x00E8: case 0x00EC: case 0x00F2: case 0x00F9:
        case 0x00D1: case 0x00F1: case 0x00C3: case 0x00E3: case 0x00D5: case 0x00F5: // ÑñÃãÕõ
        case 0x00C7: case 0x00E7: // Çç
            return true;
        default:
            return false;
    }
}
bool is_supported_cjk_punct(unsigned cp) noexcept {
    switch (cp) {
        case 0x3001: case 0x3002: case 0x300A: case 0x300B: case 0x300C: case 0x300D:
        case 0x3010: case 0x3011: case 0xFF01: case 0xFF08: case 0xFF09: case 0xFF0C:
        case 0xFF1A: case 0xFF1B: case 0xFF1F:
            return true;
        default:
            return false;
    }
}
bool supported(std::string_view text,bool nick) {
    if(text.empty() || text.size()>(nick?social_nick_bytes:social_chat_bytes))return false;
    std::size_t chars=0;bool visible=false;
    for(std::size_t i=0;i<text.size();) {
        auto c=static_cast<unsigned char>(text[i]);
        if(c<128) {
            if(nick) {if(!((c>='A'&&c<='Z') || (c>='a'&&c<='z') || (c>='0'&&c<='9') || c=='_' || c=='-'))return false;}
            else if(c<32 || c>126)return false;
            visible|=c!=' ';++i;
        } else if((c&0xe0u)==0xc0u) {
            if(i+1>=text.size())return false;
            auto d=static_cast<unsigned char>(text[i+1]);
            if((d&0xc0u)!=0x80u)return false;
            unsigned cp=((c&31u)<<6)|(d&63u);
            if(cp<0x80u)return false;
            const bool cyr = (cp>=0x410u && cp<=0x44fu) || cp==0x401u || cp==0x451u;
            const bool lat = is_supported_latin1_letter(cp) || (!nick && (cp==0x00A1u || cp==0x00BFu));
            if(!cyr && !lat)return false;
            i+=2;visible=true;
        } else if((c&0xf0u)==0xe0u) {
            if(i+2>=text.size())return false;
            auto d=static_cast<unsigned char>(text[i+1]);
            auto e=static_cast<unsigned char>(text[i+2]);
            if((d&0xc0u)!=0x80u || (e&0xc0u)!=0x80u)return false;
            unsigned cp=((c&15u)<<12)|((d&63u)<<6)|(e&63u);
            if(cp<0x800u || (cp>=0xD800u && cp<=0xDFFFu))return false;
            const bool cjk = (cp>=0x4E00u && cp<=0x9FFFu) || (!nick && is_supported_cjk_punct(cp));
            if(!cjk)return false;
            i+=3;visible=true;
        } else {
            return false;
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
        if((c&0xe0u)==0xc0u) {
            if(i>=text.size())break;
            auto d=static_cast<unsigned char>(text[i++]);
            unsigned cp=((c&31u)<<6)|(d&63u);
            if(cp>=0x430u && cp<=0x44fu)cp-=0x20u;
            else if(cp==0x451u)cp=0x401u;
            else if(cp>=0xE0u && cp<=0xFEu && cp!=0xF7u)cp-=0x20u;
            out+=static_cast<char>(0xc0u|(cp>>6));out+=static_cast<char>(0x80u|(cp&63u));
            continue;
        }
        if((c&0xf0u)==0xe0u) {
            if(i+1>=text.size())break;
            out+=static_cast<char>(c);
            out+=text[i++];
            out+=text[i++];
            continue;
        }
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
