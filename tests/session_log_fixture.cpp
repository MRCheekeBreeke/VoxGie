#include "voxgie/session_log.hpp"
#include <iostream>
#include <string>
#include <thread>
#include <vector>
int main() {
    voxgie::SessionLog log("client");
    if(!log.active()) return 1;
    std::cout<<log.path().string()<<std::endl;
    log.request("client","127.0.0.1","CHAT \xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82", "OK");
    log.write("malformed",{{"text",std::string("\xff\n\"",3)}});
    std::vector<std::thread> workers;
    for(int n=0;n<4;++n)workers.emplace_back([&] {for(int i=0;i<2500;++i)log.write("bulk",{{"data",std::string(1024,'x')}});});
    for(auto& t:workers)t.join();
}
