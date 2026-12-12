#include "voxgie/broken_bonds.hpp"
#include "voxgie/storage.hpp"
#include "voxgie/structural_load.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

#define CHECK(x) do { if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);} } while(0)
using namespace voxgie;
namespace {
void replace_checksum(std::vector<std::uint8_t>& bytes) {
    std::uint32_t h=2166136261u;
    for(std::size_t i=0;i+4<bytes.size();++i)h=(h^bytes[i])*16777619u;
    for(int i=0;i<4;++i)bytes[bytes.size()-4+i]=static_cast<std::uint8_t>(h>>(24-8*i));
}
bool invalid(const std::vector<std::uint8_t>& bytes) {
    try {(void)decode_broken_bonds(bytes);return false;}catch(const std::runtime_error&){return true;}
}
}
int main() {
    auto edge=make_voxel_bond({15,200,-1},{16,200,-1});CHECK(edge);
    CHECK(edge==make_voxel_bond({16,200,-1},{15,200,-1}));
    CHECK((voxel_bond_other(*edge)==Vec3{16,200,-1}));
    CHECK(!make_voxel_bond({0,0,0},{0,0,0}));
    CHECK(!make_voxel_bond({0,0,0},{1,1,0}));
    CHECK(!make_voxel_bond({coordinate_limit,0,0},{coordinate_limit-1,0,0}));
    CHECK(!valid_voxel_bond({{coordinate_limit-1,0,0},0}));
    CHECK(!valid_voxel_bond({{0,vertical_coordinate_limit-1,0},1}));
    CHECK(!valid_voxel_bond({{0,0,0},3}));
    CHECK((voxel_bond_other({{std::numeric_limits<std::int64_t>::max(),0,0},0})==
           Vec3{std::numeric_limits<std::int64_t>::max(),0,0}));

    BrokenBonds bonds;CHECK(bonds.insert(*edge));CHECK(bonds.insert(*edge));CHECK(bonds.size()==1);
    const auto ca=address_of(edge->first).chunk,cb=address_of(voxel_bond_other(*edge)).chunk;
    CHECK(!(ca==cb));CHECK(bonds.in_chunk(ca)->contains(*edge));CHECK(bonds.in_chunk(cb)->contains(*edge));
    CHECK(!bonds.touches_chunk({20,20,20}));
    const auto another=*make_voxel_bond({-3,203,-3},{-3,202,-3});CHECK(bonds.insert(another));
    const auto encoded=encode_broken_bonds(bonds);
    BrokenBonds reordered;CHECK(reordered.insert(another));CHECK(reordered.insert(*edge));
    CHECK(encode_broken_bonds(reordered)==encoded);
    auto restored=decode_broken_bonds(encoded);
    CHECK(restored.size()==2 && restored.contains(*edge) && restored.contains(another));
    CHECK(restored.erase(*edge) && !restored.erase(*edge));
    CHECK(!restored.touches_chunk(ca) && !restored.touches_chunk(cb));
    CHECK(restored.contains(another));
    auto bad=encoded;bad.back()^=1;CHECK(invalid(bad));
    bad=encoded;bad.pop_back();CHECK(invalid(bad));
    bad=encoded;bad[0]='X';CHECK(invalid(bad));
    bad=encoded;bad[9+24]=3;replace_checksum(bad);CHECK(invalid(bad));
    // Two identical records with a valid checksum are still rejected.
    bad=encoded;std::copy_n(bad.begin()+9,25,bad.begin()+34);replace_checksum(bad);CHECK(invalid(bad));
    CHECK(decode_broken_bonds(encode_broken_bonds(BrokenBonds{})).size()==0);
    // The global bound is enforced without losing the existing set. Duplicate
    // insertions still succeed at capacity; deleting one face makes room again.
    {
        BrokenBonds full;
        for(std::size_t i=0;i<max_broken_bonds;++i)
            CHECK(full.insert({{static_cast<std::int64_t>(i),500,0},0}));
        CHECK(full.size()==max_broken_bonds);
        const VoxelBond extra{{static_cast<std::int64_t>(max_broken_bonds),500,0},0};
        CHECK(!full.insert(extra) && full.size()==max_broken_bonds);
        CHECK(full.insert({{0,500,0},0}));
        const auto snapshot=encode_broken_bonds(full);
        CHECK(snapshot.size()==max_bond_snapshot_bytes);
        {auto copy=decode_broken_bonds(snapshot);CHECK(copy.size()==max_broken_bonds && copy.contains({{0,500,0},0}));}
        CHECK(full.erase({{0,500,0},0}) && full.insert(extra) && full.size()==max_broken_bonds);
    }
    namespace fs=std::filesystem;
    const auto base=fs::temp_directory_path()/("voxgie-bonds-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(base);
    const Vec3 p{15,400,0},q{16,400,0},r{17,400,0},remote{100,400,0};
    const auto ab=*make_voxel_bond(p,q),bc=*make_voxel_bond(q,r),far=*make_voxel_bond(remote,{101,400,0});
    // Ordinary durable writes and per-endpoint invalidation, including a bond
    // that crosses the chunk boundary. Unrelated edits must not heal it.
    {
        World world;Storage store(base/"durable");store.load(world);std::string error;
        for(auto cell:{p,q,r,remote,Vec3{101,400,0}})CHECK(store.set(world,cell,stone,error));
        CHECK(store.set_chunks(world,{},error,{ab,bc,far}));
        CHECK(store.broken_bonds().size()==3 && store.bond_broken(ab));
        CHECK(store.set(world,{14,400,0},oak_wood,error));
        CHECK(store.set(world,p,stone,error));CHECK(store.broken_bonds().size()==3);
        CHECK(!store.set_chunks(world,{},error,{{{0,0,0},3}}) && error=="range");
        CHECK(store.broken_bonds().size()==3);
    }
    {
        World world;Storage store(base/"durable");store.load(world);std::string error;
        CHECK(store.broken_bonds().size()==3 && store.bond_broken(ab) && store.bond_broken(far));
        CHECK(store.set(world,q,air,error));CHECK(!store.bond_broken(ab) && !store.bond_broken(bc) && store.bond_broken(far));
        CHECK(store.set(world,q,stone,error));CHECK(!store.bond_broken(ab)); // no ABA resurrection
    }
    {World world;Storage store(base/"durable");store.load(world);CHECK(store.broken_bonds().size()==1 && store.bond_broken(far));}
    // A real load solve breaks one face of a loop while the alternative
    // route keeps everything attached. Save its actual output, reload, and
    // then remove the alternate route: the old failed face must still count.
    const auto loop_dir=base/"load-loop";
    const Vec3 origin{300,400,0};
    const auto face=*make_voxel_bond(origin,{301,400,0});
    auto anchor=[&](Vec3 p){return p==Vec3{300,399,0}?Voxel(stone):Voxel(air);};
    auto mass=[](Vec3,Voxel){return std::uint64_t(10);};
    auto strength=[](Voxel v){return v==red_lamp?BondStrength{24,12}:BondStrength{100,100};};
    std::vector<BodyCell> loop={{{0,0,0},stone},{{1,0,0},red_lamp},{{0,1,0},stone},{{1,1,0},stone}};
    {
        World world;Storage store(loop_dir);store.load(world);std::string error;
        for(const auto& c:loop)CHECK(store.set(world,{origin.x+c.position.x,origin.y+c.position.y,origin.z+c.position.z},c.material,error));
        CHECK(store.set(world,{300,399,0},stone,error));
        auto result=plan_anchored_load(origin,loop,anchor,mass,strength);
        CHECK(result.valid && !result.fractured && !result.failed_bonds.empty());
        CHECK(store.set_chunks(world,{},error,result.failed_bonds) && store.bond_broken(face));
    }
    {
        World world;Storage store(loop_dir);store.load(world);std::string error;
        auto damaged=[&](const VoxelBond& b){return store.bond_broken(b);};
        auto repeat=plan_anchored_load(origin,loop,anchor,mass,strength,8192,damaged);
        CHECK(repeat.valid && !repeat.fractured && repeat.failed_bonds.empty());
        CHECK(store.set(world,{300,401,0},air,error));CHECK(store.set(world,{301,401,0},air,error));
        loop.resize(2);
        auto final=plan_anchored_load(origin,loop,anchor,mass,strength,8192,damaged);
        CHECK(final.valid && final.fractured && final.detached_components.size()==1 && final.detached_components[0].size()==1);
    }
    // Fast staging coalesces terrain and bond state, including removing a bond
    // before checkpoint and recreating its endpoint with the same material.
    {
        World world;Storage store(base/"fast");store.load(world);store.set_fast_io(true);std::string error;
        auto c0=world.chunk(address_of(p).chunk),c1=world.chunk(address_of(q).chunk);
        c0[index(15,0,0)]=stone;c1[index(0,0,0)]=stone;
        CHECK(store.stage_fast_chunks(world,{{address_of(p).chunk,c0},{address_of(q).chunk,c1}},error,{ab}));
        CHECK(store.bond_broken(ab) && store.has_deferred());
        CHECK(store.flush_deferred(world,error) && !store.has_deferred());
        CHECK(store.set(world,p,air,error));CHECK(!store.bond_broken(ab));
        CHECK(store.set(world,p,stone,error));
    }
    {World world;Storage store(base/"fast");store.load(world);CHECK(store.broken_bonds().size()==0 && world.get(p)==stone && world.get(q)==stone);}
    // Fail after publishing a journal: replay must restore both chunks, the body
    // snapshot and the cross-chunk bond together, never a half-applied edit.
    const auto recovery=base/"recovery";
    {
        World world;Storage store(recovery);store.load(world);std::string error;
        auto c0=world.chunk(address_of(p).chunk),c1=world.chunk(address_of(q).chunk);
        c0[index(15,0,0)]=stone;c1[index(0,0,0)]=stone;
        auto body=VoxelBody::create({40,400,0},{{{0,0,0},oak_wood}});CHECK(body);
        fs::create_directory(recovery/"bonds.vgb");
        CHECK(!store.set_scene(world,{{address_of(p).chunk,c0},{address_of(q).chunk,c1}},{{7,*body}},error,{ab}));
        CHECK(store.poisoned() && fs::exists(recovery/".transaction.vgj"));
    }
    fs::remove(recovery/"bonds.vgb");
    // Corrupt a published journal and verify startup refuses to replay any
    // chunk. Restore it afterwards to exercise the successful recovery path.
    const auto journal_path=recovery/".transaction.vgj";
    std::vector<std::pair<fs::path,std::vector<char>>> before;
    for(const auto& e:fs::directory_iterator(recovery))if(e.path().extension()==".vgc") {
        std::ifstream in(e.path(),std::ios::binary);
        before.emplace_back(e.path(),std::vector<char>(std::istreambuf_iterator<char>(in),{}));
    }
    char checksum_last=0;
    {std::fstream file(journal_path,std::ios::binary|std::ios::in|std::ios::out);
     CHECK(bool(file));file.seekg(-1,std::ios::end);file.get(checksum_last);file.seekp(-1,std::ios::end);file.put(char(checksum_last^1));}
    {bool rejected=false;try{World world;Storage store(recovery);store.load(world);}catch(const std::exception&){rejected=true;}CHECK(rejected);}
    for(const auto& [path,expected]:before) {
        std::ifstream in(path,std::ios::binary);std::vector<char> after((std::istreambuf_iterator<char>(in)),{});CHECK(after==expected);
    }
    {std::fstream file(journal_path,std::ios::binary|std::ios::in|std::ios::out);
     CHECK(bool(file));file.seekp(-1,std::ios::end);file.put(checksum_last);}
    {
        World world;Storage store(recovery);store.load(world);
        CHECK(world.get(p)==stone && world.get(q)==stone && store.bond_broken(ab));
        auto bodies=store.load_bodies();CHECK(bodies.size()==1 && bodies[0].id==7);
        CHECK(!fs::exists(recovery/".transaction.vgj"));
    }
    // A legacy-format journal can coexist with an unchanged bond snapshot.
    // Validate that snapshot before replay, rather than writing chunks first
    // and only then discovering corruption.
    const auto legacy=base/"legacy-journal";
    {
        World world;Storage store(legacy);store.load(world);std::string error;
        CHECK(store.set(world,p,stone,error));CHECK(store.set(world,q,stone,error));
        CHECK(store.set_chunks(world,{},error,{ab}));
        auto body=VoxelBody::create({40,400,0},{{{0,0,0},oak_wood}});CHECK(body);
        auto c=world.chunk(address_of(remote).chunk);auto a=address_of(remote);c[index(a.x,a.y,a.z)]=stone;
        fs::create_directory(legacy/"bodies.vgo");
        CHECK(!store.set_scene(world,{{a.chunk,c}},{{8,*body}},error));
        CHECK(store.poisoned());
    }
    fs::remove(legacy/"bodies.vgo");
    char last=0;
    {std::fstream file(legacy/"bonds.vgb",std::ios::binary|std::ios::in|std::ios::out);
     CHECK(bool(file));file.seekg(-1,std::ios::end);file.get(last);file.seekp(-1,std::ios::end);file.put(char(last^1));}
    {bool rejected=false;try{World world;Storage store(legacy);store.load(world);}catch(const std::exception&){rejected=true;}CHECK(rejected);}
    CHECK(fs::exists(legacy/".transaction.vgj") && !fs::exists(legacy/"bodies.vgo"));
    {std::fstream file(legacy/"bonds.vgb",std::ios::binary|std::ios::in|std::ios::out);
     CHECK(bool(file));file.seekp(-1,std::ios::end);file.put(last);}
    {World world;Storage store(legacy);store.load(world);CHECK(store.bond_broken(ab) && store.load_bodies().size()==1 && world.get(remote)==stone);}
    // Graceful destruction of a fast store must also use a recoverable journal.
    const auto shutdown=base/"shutdown";
    {
        World world;Storage store(shutdown);store.load(world);store.set_fast_io(true);std::string error;
        auto c0=world.chunk(address_of(p).chunk),c1=world.chunk(address_of(q).chunk);
        c0[index(15,0,0)]=stone;c1[index(0,0,0)]=stone;
        CHECK(store.stage_fast_chunks(world,{{address_of(p).chunk,c0},{address_of(q).chunk,c1}},error,{ab}));
        fs::create_directory(shutdown/"bonds.vgb"); // fail after journal publication
    }
    CHECK(fs::exists(shutdown/".transaction.vgj"));fs::remove(shutdown/"bonds.vgb");
    {World world;Storage store(shutdown);store.load(world);CHECK(world.get(p)==stone && world.get(q)==stone && store.bond_broken(ab));}
    // A damaged file or absent format marker must never silently discard state.
    {
        std::fstream file(shutdown/"bonds.vgb",std::ios::binary|std::ios::in|std::ios::out);
        CHECK(bool(file));file.seekp(-1,std::ios::end);file.put('X');
    }
    {bool rejected=false;try{World world;Storage store(shutdown);store.load(world);}catch(const std::exception&){rejected=true;}CHECK(rejected);}
    {std::ofstream file(recovery/"generator.txt",std::ios::trunc);file<<"biomes-7+objects-1\n";}
    {bool rejected=false;try{World world;Storage store(recovery);store.load(world);}catch(const std::exception&){rejected=true;}CHECK(rejected);}
    std::error_code ec;fs::remove_all(base,ec);
    std::cout<<"Canonical bounded broken-bond index, transactions and recovery verified\n";
}
