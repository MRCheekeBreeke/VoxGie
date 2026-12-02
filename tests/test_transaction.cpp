#include "voxgie/storage.hpp"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#define CHECK(x) do { if(!(x)) {std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);} } while(0)
using namespace voxgie;
namespace fs=std::filesystem;
int main() {
    auto dir=fs::temp_directory_path()/("voxgie-transaction-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    const Vec3 a{0,10,0},b{1,10,0};
    auto journal=dir/".transaction.vgj";
    {
        World w(2);Storage s(dir);s.load(w);std::string error;
        auto first=w.chunk(a),second=w.chunk(b);
        first[index(15,0,0)]=stone;second[index(0,0,0)]=dirt;
        CHECK(!s.set_chunks(w,{{a,first},{a,first}},error));CHECK(!s.poisoned());CHECK(!fs::exists(journal));
        auto third=w.chunk({2,10,0});third[0]=stone;
        CHECK(!s.set_chunks(w,{{a,first},{b,second},{{2,10,0},third}},error));CHECK(error=="capacity");CHECK(w.modified_chunks()==0);
        CHECK(s.set_chunks(w,{{a,first},{b,second}},error));
        CHECK(w.get({15,160,0})==stone);CHECK(w.get({16,160,0})==dirt);CHECK(!fs::exists(journal));
    }
    {
        World w(2);Storage s(dir);s.load(w);std::string error;
        CHECK(w.get({15,160,0})==stone);CHECK(w.get({16,160,0})==dirt);
        auto first=w.chunk(a),second=w.chunk(b);first[index(15,0,0)]=air;second[index(0,0,0)]=air;
        // Force failure on second chunk after the durable journal and first
        // chunk are written. This is portable to Windows and POSIX.
        fs::remove(dir/"1_10_0.vgc");fs::create_directory(dir/"1_10_0.vgc");
        CHECK(!s.set_chunks(w,{{b,second},{a,first}},error));CHECK(s.poisoned());CHECK(fs::exists(journal));
        CHECK(w.get({15,160,0})==air);CHECK(w.get({16,160,0})==dirt);
        CHECK(!s.set(w,{1,160,0},stone,error));CHECK(!s.set_chunk(w,a,first,error));
    }
    fs::remove(dir/"1_10_0.vgc");
    // A corrupt committed journal must not be silently discarded or served.
    auto original=[&]{std::ifstream in(journal,std::ios::binary);return std::vector<char>((std::istreambuf_iterator<char>(in)),{});}();
    auto corrupt=original;corrupt[20]^=1;
    {std::ofstream out(journal,std::ios::binary|std::ios::trunc);out.write(corrupt.data(),corrupt.size());}
    {
        bool failed=false;try {World w(2);Storage s(dir);s.load(w);} catch(const std::exception&) {failed=true;}
        CHECK(failed);CHECK(fs::exists(journal));
    }
    {std::ofstream out(journal,std::ios::binary|std::ios::trunc);out.write(original.data(),original.size());}
    {
        World w(2);Storage s(dir);s.load(w);
        CHECK(!s.poisoned());CHECK(!fs::exists(journal));CHECK(w.get({15,160,0})==air);CHECK(w.get({16,160,0})==air);
    }
    {
        World w(2);Storage s(dir);s.load(w);CHECK(w.get({15,160,0})==air);CHECK(w.get({16,160,0})==air);
    }
    fs::remove_all(dir);
    std::cout<<"Transaction validation, failure, durable recovery, checksum and restart verified\n";
}
