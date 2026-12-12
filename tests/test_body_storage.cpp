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

    // Body-local fractures survive serialization, edits and motion. A single
    // crack in a loop leaves it connected, but removing the other path splits.
    auto loop=VoxelBody::create({15,180,0},{{{0,0,0},stone},{{1,0,0},oak_wood},{{0,1,0},stone},{{1,1,0},oak_wood}});CHECK(loop);
    auto crack=*make_body_bond({0,0,0},{1,0,0});
    auto cracked=loop->with_broken_bonds({crack});CHECK(cracked && cracked->broken_bonds().contains(crack));
    CHECK(!loop->with_broken_bonds({crack,crack}));
    CHECK(!loop->with_broken_bonds({VoxelBond{{0,0,0},3}}));
    CHECK(!loop->with_broken_bonds({VoxelBond{{20,0,0},0}}));
    CHECK(!loop->with_broken_bonds({crack,*make_body_bond({0,0,0},{0,1,0})}));
    auto split=cracked->edited({{{0,1,0},air}});CHECK(split && split->size()==2);
    CHECK((*split)[0].cells().size()+(*split)[1].cells().size()==3);
    auto kept=cracked->edited({{{1,1,0},stone}});CHECK(kept && kept->size()==1 && (*kept)[0].broken_bonds().contains(crack));
    auto replaced=cracked->edited({{{1,0,0},stone}});CHECK(replaced && replaced->size()==1 && (*replaced)[0].broken_bonds().empty());
    RigidState6D st{};st.com_pos={15.7,180.5,0.5};st.local_com={0.5,0.5,0.5};st.orient=Quatd::from_axis_angle({0,0,1},.3);
    // Body-local coordinates may exceed world limits while origin + local is
    // valid. Their bonds must not use terrain-coordinate validation.
    {
        const std::int64_t base=coordinate_limit+10;
        auto wide=VoxelBody::create({-coordinate_limit,180,0},{{{base,0,0},stone},{{base+1,0,0},stone},{{base,1,0},stone},{{base+1,1,0},stone}});CHECK(wide);
        const auto face=*make_body_bond({base,0,0},{base+1,0,0});
        CHECK(!make_voxel_bond({base,0,0},{base+1,0,0}));
        auto wide_crack=wide->with_broken_bonds({face});CHECK(wide_crack);
        auto saved=decode_bodies(encode_bodies({{9,*wide_crack}}));
        CHECK(saved.size()==1 && saved[0].body.broken_bonds().contains(face));
    }
    auto v5=encode_bodies({{5,*cracked,std::nullopt,st},{8,*second}});
    CHECK(std::string(v5.begin(),v5.begin()+5)=="VGO05");
    auto v5_round=decode_bodies(v5);CHECK(v5_round.size()==2 && v5_round[0].rigid6d);
    CHECK(v5_round[0].body.broken_bonds()==cracked->broken_bonds());
    CHECK(v5_round[0].body.cells()==cracked->cells());
    CHECK(encode_bodies(v5_round)==v5);
    auto corrupt_bond=v5; // first body's last face axis follows its 4 cell records
    constexpr std::size_t v5_first_axis=9+8+24+16+4+1+137+4*26+4+24;
    CHECK(v5_first_axis<v5.size()-4);corrupt_bond[v5_first_axis]=3;checksum(corrupt_bond);CHECK(rejected(corrupt_bond));

    auto dir=fs::temp_directory_path()/("voxgie-bodies-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));fs::create_directories(dir);
    auto damage_dir=dir/"local-damage";fs::create_directories(damage_dir);
    {
        World w;Storage store(damage_dir);store.load(w);std::string error;
        CHECK(store.set_scene(w,{},{{5,*cracked,std::nullopt,st}},error));
        std::ifstream in(damage_dir/"generator.txt");std::string marker;in>>marker;
        CHECK(marker.ends_with("+bodybonds-1"));
    }
    {World w;Storage store(damage_dir);store.load(w);auto saved=store.load_bodies();
     CHECK(saved.size()==1 && saved[0].rigid6d && saved[0].body.broken_bonds().contains(crack));}
    // A missing damage format marker is never silently accepted.
    {std::ofstream meta(damage_dir/"generator.txt",std::ios::trunc);meta<<"biomes-7+objects-1+rigid6d-1+voxels16-1\n";}
    bool marker_rejected=false;try {World w;Storage store(damage_dir);store.load(w);}catch(const std::exception&){marker_rejected=true;}
    CHECK(marker_rejected);
    // VGO05 is part of the same crash-recoverable transaction as terrain.
    auto damage_recovery=dir/"damage-recovery";fs::create_directories(damage_recovery);
    {
        World w;Storage store(damage_recovery);store.load(w);std::string error;
        CHECK(store.set_scene(w,{},{{5,*loop}},error));
        fs::remove(damage_recovery/"bodies.vgo");fs::create_directory(damage_recovery/"bodies.vgo");
        auto a=address_of({100,190,0});auto ch=w.chunk(a.chunk);ch[index(a.x,a.y,a.z)]=stone;
        CHECK(!store.set_scene(w,{{a.chunk,ch}},{{5,*cracked,std::nullopt,st}},error));
        CHECK(store.poisoned() && fs::exists(damage_recovery/".transaction.vgj"));
    }
    fs::remove(damage_recovery/"bodies.vgo");
    {World w;Storage store(damage_recovery);store.load(w);auto saved=store.load_bodies();
     CHECK(w.get({100,190,0})==stone && saved.size()==1 && saved[0].rigid6d && saved[0].body.broken_bonds().contains(crack));}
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
