#include "voxgie/nickname_registry.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstdlib>
#define CHECK(x) do { if(!(x)) {std::cerr << "FAIL " << __LINE__ << " " << #x << '\n'; std::exit(1);} } while(0)
using namespace voxgie;
int main() {
    auto world=std::filesystem::temp_directory_path()/"voxgie_nickname_registry_test";
    std::filesystem::remove_all(world);
    NicknameRegistry r(world);
    CHECK(r.load());
    CHECK(r.admit("device1","Alice",false,false).empty());
    CHECK(r.admit("device1","ALICE",false,false).empty());
    CHECK(r.admit("device1","Other",false,false)=="nickname_locked");
    CHECK(r.admit("device2","alice",false,false)=="nickname_owned");
    CHECK(r.admit("device2","Bob",false,false).empty());
    CHECK(r.admit("device2","Other",true,false).empty());
    CHECK(r.admit("device1","other",true,false)=="nickname_owned");
    CHECK(r.admit("device1","other",true,true).empty());
    NicknameRegistry restarted(world);CHECK(restarted.load());
    CHECK(restarted.admit("device1","OTHER",false,true)=="nickname_locked");
    CHECK(restarted.admit("device3","Other",true,false)=="nickname_owned");
    CHECK(restarted.admit("device3","Other",false,true).empty());
    NicknameRegistry shared(world);CHECK(shared.load());
    CHECK(shared.admit("device3","Alice",false,true)=="nickname_locked");
    CHECK(shared.admit("device3","Other",false,false)=="nickname_owned");
    {std::ofstream f(world/"nicknames.v1",std::ios::trunc);f<<"damaged";}
    NicknameRegistry corrupted(world);CHECK(!corrupted.load());
    CHECK(corrupted.admit("device4","Alice",true,true)=="nickname_store");
    std::filesystem::remove_all(world);
    std::cout << "Authenticated nickname ownership and persistence verified\n";
}
