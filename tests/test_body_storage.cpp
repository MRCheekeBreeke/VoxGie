#include "voxgie/storage.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#define CHECK(x) do{if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}}while(0)
using namespace voxgie;
namespace fs=std::filesystem;
bool rejected(const std::vector<std::uint8_t>& v) {try{(void)decode_bodies(v);return false;}catch(const std::exception&){return true;}}
void checksum(std::vector<std::uint8_t>& v) {std::uint32_t h=2166136261u;for(std::size_t i=0;i<v.size()-4;++i)h=(h^v[i])*16777619u;for(int i=0;i<4;++i)v[v.size()-4+i]=static_cast<std::uint8_t>(h>>(24-i*8));}
int main() {
    // The size guard must accommodate the widest valid VGO04 cell record,
    // not the shorter legacy record, at the configured maximum voxel count.
    static_assert(max_body_snapshot_bytes>=5+4+max_stored_body_voxels*26+4);
    auto body=VoxelBody::create({15,160,0},{{{0,0,0},oak_bark},{{1,0,0},oak_wood}});CHECK(body);
    body->fall(.05,[](Vec3){return false;});CHECK(body->offset_y()>0 && body->velocity_y()<0);
    auto second=VoxelBody::create({-400,1234,-1},{{{0,0,0},stone}});CHECK(second);
    std::vector<StoredBody> bodies{{2,*body},{1,*second}};
    auto data=encode_bodies(bodies);std::reverse(bodies.begin(),bodies.end());CHECK(data==encode_bodies(bodies));
    auto round=decode_bodies(data);CHECK(round.size()==2 && round[0].id==1 && round[1].id==2);
    CHECK(round[1].body.origin()==body->origin());CHECK(round[1].body.offset_y()==body->offset_y());CHECK(round[1].body.velocity_y()==body->velocity_y());CHECK(round[1].body.cells()==body->cells());
    auto before=*body;before.fall(.05,[](Vec3){return false;});round[1].body.fall(.05,[](Vec3){return false;});
    CHECK(round[1].body.origin()==before.origin() && round[1].body.offset_y()==before.offset_y() && round[1].body.velocity_y()==before.velocity_y());
    CHECK(decode_bodies(encode_bodies({})).empty());
    auto bad=data;bad[15]^=1;CHECK(rejected(bad));
    bad=data;bad.pop_back();CHECK(rejected(bad));
    // Offset in the first record is IEEE-754 NaN, with a valid checksum.
    bad=data;for(int i=0;i<8;++i)bad[41+i]=0;bad[41]=0x7f;bad[42]=0xf8;checksum(bad);CHECK(rejected(bad));
    bool threw=false;try{(void)encode_bodies({{1,*second},{1,*body}});}catch(const std::exception&){threw=true;}CHECK(threw);
    CHECK(!VoxelBody::restore({0,0,0},{{{0,0,0},stone}},0,std::numeric_limits<double>::infinity()));
    CHECK(!VoxelBody::restore({0,0,0},{{{0,0,0},stone}},1,0));

    // A versioned angular snapshot preserves pose and motion without changing
    // the encoding of older unrotated bodies.
    auto bar=VoxelBody::create({0,160,0},{{{0,0,0},oak_wood},{{1,0,0},oak_wood}});CHECK(bar);
    auto motion=RotationMotion::begin(*bar,{0,1,{1,0,0}},[](Vec3){return false;},100000);CHECK(motion);
    CHECK(motion->advance(.05,1,[](Vec3){return false;},100000)==RotationMotion::Step::moved);
    std::vector<StoredBody> rotating{{3,*bar,*motion},{4,*second}};
    auto v2=encode_bodies(rotating);CHECK(std::string(v2.begin(),v2.begin()+5)=="VGO02");
    auto restored=decode_bodies(v2);CHECK(restored.size()==2 && restored[0].rotation && !restored[1].rotation);
    CHECK(restored[0].rotation->angle()==motion->angle() && restored[0].body.cells()==bar->cells());
    CHECK(restored[0].rotation->pivot().pivot==Vec3(1,0,0));
    CHECK(restored[0].rotation->advance(.05,1,[](Vec3){return false;},100000)==RotationMotion::Step::moved);
    CHECK(std::abs(restored[0].rotation->angle()+.1)<1e-12);
    auto malformed=v2;malformed[61]=2;checksum(malformed);CHECK(rejected(malformed)); // invalid flag
    malformed=v2;for(int i=0;i<8;++i)malformed[88+i]=0;malformed[88]=0x7f;malformed[89]=0xf8;checksum(malformed);CHECK(rejected(malformed)); // NaN angle
    bool mismatch=false;try{(void)encode_bodies({{3,*second,*motion}});}catch(const std::exception&){mismatch=true;}CHECK(mismatch);
    CHECK(!RotationMotion::restore(*bar,{0,1,{1,0,0}},.5,false,[](Vec3){return false;},100000));

    auto dir=fs::temp_directory_path()/("voxgie-bodies-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));fs::create_directories(dir);
    const Vec3 a{0,10,0},b{1,10,0};
    auto initial=VoxelBody::create({15,160,0},{{{0,0,0},oak_bark},{{1,0,0},oak_wood}});CHECK(initial);
    {
        World w(4);Storage store(dir);store.load(w);CHECK(store.load_bodies().empty());std::string error;
        CHECK(store.set(w,{15,160,0},oak_bark,error));CHECK(store.set(w,{16,160,0},oak_wood,error));
        auto ca=w.chunk(a),cb=w.chunk(b);ca[index(15,0,0)]=air;cb[index(0,0,0)]=air;
        CHECK(store.set_scene(w,{{a,ca},{b,cb}},{{7,*initial}},error));
        {std::ifstream in(dir/"generator.txt");std::string marker;in>>marker;CHECK(marker=="biomes-7+objects-1");}
        CHECK(w.get({15,160,0})==air && w.get({16,160,0})==air);
        auto saved=store.load_bodies();CHECK(saved.size()==1 && saved[0].id==7 && saved[0].body.cells().size()==2);
        CHECK(store.set_scene(w,{},{{7,*body}},error));
    }
    {
        World w(4);Storage store(dir);store.load(w);auto saved=store.load_bodies();
        CHECK(w.get({15,160,0})==air && w.get({16,160,0})==air);
        CHECK(saved.size()==1 && saved[0].body.offset_y()==body->offset_y() && saved[0].body.velocity_y()==body->velocity_y());
        std::string error;CHECK(!store.set_scene(w,{},{{7,*body},{7,*body}},error));CHECK(!store.poisoned());
    }
    // Force an I/O failure after the terrain change but before publishing the
    // new body snapshot. A restart must roll both forward together.
    fs::remove(dir/"bodies.vgo");fs::create_directory(dir/"bodies.vgo");
    {
        World w(4);Storage store(dir);
        // Restore body-file obstruction after loading; load rightly rejects a directory.
        fs::remove(dir/"bodies.vgo");store.load(w);fs::create_directory(dir/"bodies.vgo");
        std::string error;auto ca=w.chunk(a);ca[index(15,0,0)]=stone;
        CHECK(!store.set_scene(w,{{a,ca}},{{9,*initial}},error));CHECK(store.poisoned());
        CHECK(fs::exists(dir/".transaction.vgj"));CHECK(w.get({15,160,0})==stone);
        bool fail=false;try{(void)store.load_bodies();}catch(const std::exception&){fail=true;}CHECK(fail);
    }
    fs::remove(dir/"bodies.vgo");
    {
        World w(4);Storage store(dir);store.load(w);auto saved=store.load_bodies();
        CHECK(w.get({15,160,0})==stone && saved.size()==1 && saved[0].id==9 && saved[0].body.cells()==initial->cells());
        CHECK(!fs::exists(dir/".transaction.vgj"));
    }
    {
        World w(4);Storage store(dir);store.load(w);auto saved=store.load_bodies();CHECK(saved.size()==1 && saved[0].id==9);
        std::string error;CHECK(store.set_scene(w,{}, {},error));CHECK(store.load_bodies().empty());
    }
    // The server refuses a damaged body file instead of silently discarding it.
    {std::ofstream out(dir/"bodies.vgo",std::ios::binary|std::ios::trunc);out<<"corrupt";}
    bool failed=false;try{World w(4);Storage s(dir);s.load(w);}catch(const std::exception&){failed=true;}CHECK(failed);
    // Validate a journal's embedded body data before replaying any terrain.
    auto dir2=dir/"second";fs::create_directories(dir2);
    {
        World w(4);Storage store(dir2);store.load(w);auto chunk=w.chunk(a);chunk[0]=stone;
        fs::create_directory(dir2/"0_10_0.vgc");std::string error;
        CHECK(!store.set_scene(w,{{a,chunk}},{{9,*initial}},error));CHECK(store.poisoned());
    }
    fs::remove(dir2/"0_10_0.vgc");auto journal=dir2/".transaction.vgj";
    auto journal_bytes=[&]{std::ifstream in(journal,std::ios::binary);return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)),{});}();
    auto bad_journal=journal_bytes;bad_journal[13+24+chunk_volume+9]^=1;checksum(bad_journal);
    {std::ofstream out(journal,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(bad_journal.data()),bad_journal.size());}
    failed=false;try{World w(4);Storage s(dir2);s.load(w);}catch(const std::exception&){failed=true;}
    CHECK(failed && !fs::exists(dir2/"0_10_0.vgc") && fs::exists(journal));
    {std::ofstream out(journal,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(journal_bytes.data()),journal_bytes.size());}
    {World w(4);Storage s(dir2);s.load(w);CHECK(w.chunk(a)[0]==stone);CHECK(s.load_bodies().size()==1);}
    // Pin the new marker before journal publication; add grain/water formats
    // later without losing that marker. Old versions reject the world metadata.
    auto spin=dir/"rotation";fs::create_directories(spin);
    {
        World w;Storage store(spin);store.load(w);std::string error;
        CHECK(store.set_scene(w,{},rotating,error));
        {std::ifstream in(spin/"generator.txt");std::string marker;in>>marker;CHECK(marker=="biomes-7+objects-1+rotation-1");}
        auto c=w.chunk({0,20,0});c[0]=make_grain(sand);CHECK(store.set_scene(w,{{{0,20,0},c}},rotating,error));
        c[1]=make_water(3);CHECK(store.set_scene(w,{{{0,20,0},c}},rotating,error));
        {std::ifstream in(spin/"generator.txt");std::string marker;in>>marker;CHECK(marker=="biomes-7+objects-1+grains-1+water-1+rotation-1");}
    }
    {
        World w;Storage store(spin);store.load(w);auto loaded=store.load_bodies();
        CHECK(loaded.size()==2 && loaded[0].rotation && loaded[0].rotation->angle()==motion->angle());
    }
    // Crash after publishing a rotation journal must restore both terrain and
    // angular pose atomically, just like older body transactions.
    auto spin_recovery=dir/"rotation-recovery";fs::create_directories(spin_recovery);
    {
        World w;Storage store(spin_recovery);store.load(w);std::string error;
        auto chunk=w.chunk({0,20,0});chunk[0]=stone;fs::create_directory(spin_recovery/"bodies.vgo");
        CHECK(!store.set_scene(w,{{{0,20,0},chunk}},rotating,error));
        CHECK(store.poisoned() && fs::exists(spin_recovery/".transaction.vgj"));
    }
    fs::remove(spin_recovery/"bodies.vgo");
    {
        World w;Storage store(spin_recovery);store.load(w);auto loaded=store.load_bodies();
        CHECK(w.get({0,320,0})==stone && loaded.size()==2 && loaded[0].rotation);
        CHECK(loaded[0].rotation->angle()==motion->angle());
        CHECK(!fs::exists(spin_recovery/".transaction.vgj"));
    }
    // Missing feature marker rejects the newer snapshot before serving.
    {std::ofstream out(spin/"generator.txt",std::ios::trunc);out<<"biomes-7+objects-1+grains-1+water-1\n";}
    failed=false;try{World w;Storage store(spin);store.load(w);}catch(const std::exception&){failed=true;}CHECK(failed);
    fs::remove_all(dir);
    std::cout<<"Body snapshots, motion, terrain transactions, failure recovery and corruption verified\n";
}
