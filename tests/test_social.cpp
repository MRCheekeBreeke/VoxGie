#include "voxgie/social.hpp"
#include <iostream>
#include <string>
#include <random>
void require(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
int main(){
    using namespace voxgie;
    const std::string russian="\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82";
    require(valid_nickname(russian) && valid_chat(russian),"Russian supported");
    require(social_nickname_key("\xd0\x81\xd0\x96" "abc")==social_nickname_key("\xd1\x91\xd0\xb6" "ABC"),"case folding");
    require(!valid_nickname("bad name") && !valid_nickname("\xf0\x9f\x98\x80") && !valid_nickname(std::string(17,'a')),"bad nick");
    require(!valid_chat("   ") && !valid_chat("a\nb") && !valid_chat("\xc0\x80") && !valid_chat(std::string(97,'a')),"bad chat");
    std::string decoded;require(social_unhex(social_hex(russian),decoded,96) && decoded==russian,"hex roundtrip");
    require(!social_unhex("gg",decoded,96) && !social_unhex("0",decoded,96),"bad hex");
    SocialSnapshot out;
    auto line="OK 2 0 1 7 "+social_hex(russian)+" 11 2 1 7 "+social_hex(russian)+" "+social_hex("hello")+" 2 7 "+social_hex(russian)+" "+social_hex(russian);
    require(parse_social_poll(line,0,out) && out.cursor==2 && out.players.size()==1 && out.messages.size()==2 && out.messages[1].text==russian,"valid poll");
    auto old=out.cursor;require(!parse_social_poll("OK 2 0 33",0,out) && out.cursor==old,"invalid response is not published");
    require(!parse_social_poll("OK 3 0 0 0",2,out),"missing message");
    require(!parse_social_poll("OK 0 0 2 1 41 3 1 42 3 0",0,out),"duplicate player id");
    require(!parse_social_poll("OK 0 0 2 1 41 3 2 61 3 0",0,out),"duplicate visible name");
    require(!parse_social_poll("OK 1 0 0 1 1 0 41 00",0,out),"control chat rejected");
    std::mt19937 rng(0x131beef);
    for(int iteration=0;iteration<20000;++iteration) {
        std::string arbitrary(rng()%300,' ');
        for(char& c:arbitrary)c=static_cast<char>(rng()%256);
        SocialSnapshot destination;destination.cursor=99;
        if(!parse_social_poll(arbitrary,0,destination))require(destination.cursor==99,"malformed response mutated snapshot");
        auto encoded=social_hex(arbitrary);std::string roundtrip;
        require(social_unhex(encoded,roundtrip,arbitrary.size()) && roundtrip==arbitrary,"random hex roundtrip");
        (void)valid_nickname(arbitrary);(void)valid_chat(arbitrary);
    }
    std::cout<<"Social validation, UTF-8, bounded decoding and atomic parsing passed\n";
}
