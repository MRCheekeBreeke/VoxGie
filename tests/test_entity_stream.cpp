#include "voxgie/entity_stream.hpp"
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <unordered_set>
#define CHECK(x) do {if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}}while(0)
using namespace voxgie;
int main(int argc, char** argv) {
    if(argc==2 && std::string(argv[1])=="--benchmark") {
        // Standalone reference matching the pre-optimization istringstream +
        // unconditional replica clone/rotation-sweep behaviour.
        auto ref_apply=[](std::string_view response,std::shared_ptr<const EntityReplica>& ready,Vec3& cur_origin,double& cur_offset,std::optional<RotationPivot>& cur_pivot,double& cur_angle)->bool {
            std::istringstream in{std::string(response)};std::vector<std::string> t;
            for(std::string tok;in>>tok;)t.push_back(std::move(tok));
            std::size_t n=0;
            auto integer=[](const std::string& s,auto& v){auto [p,e]=std::from_chars(s.data(),s.data()+s.size(),v);return e==std::errc{} && p==s.data()+s.size();};
            auto number=[](const std::string& s,double& v){auto [p,e]=std::from_chars(s.data(),s.data()+s.size(),v);return e==std::errc{} && p==s.data()+s.size() && std::isfinite(v);};
            if(t.size()<2 || t[0]!="OK" || !integer(t[1],n) || n>64 || t.size()!=2+14*n)return false;
            std::unordered_set<std::uint64_t> ids;
            for(std::size_t i=0;i<n;++i) {
                const auto j=2+14*i;std::uint64_t id=0,rev=0;std::size_t cnt=0;Vec3 o{};double off=0,vel=0,ang=0;int axis=0,sign=0;Vec3 piv{};
                if(!integer(t[j],id) || !ids.insert(id).second || !integer(t[j+1],rev) || !integer(t[j+2],o.x) || !integer(t[j+3],o.y) || !integer(t[j+4],o.z) ||
                   !number(t[j+5],off) || !number(t[j+6],vel) || !integer(t[j+7],cnt) || !integer(t[j+8],axis) || !integer(t[j+9],sign) ||
                   !integer(t[j+10],piv.x) || !integer(t[j+11],piv.y) || !integer(t[j+12],piv.z) || !number(t[j+13],ang))return false;
                std::optional<RotationPivot> rp;if(axis!=-1)rp=RotationPivot{axis,sign,piv};
                if(ready) {
                    auto updated=std::make_shared<EntityReplica>(*ready);
                    if(!updated->set_rotation(std::nullopt) || !updated->set_pose(o,off) || (rp && !updated->set_rotation(rp,ang)))return false;
                    ready=std::move(updated);
                }
                cur_origin=o;cur_offset=off;cur_pivot=rp;cur_angle=ang;
            }
            if(n==0)ready.reset();
            return true;
        };
        // 1) Empty entity list ("OK 0") during chunk streaming: 50,000 calls.
        {
            constexpr int iters=50000;
            auto run_ref=[&] {
                std::shared_ptr<const EntityReplica> ready;Vec3 o{};double off=0,ang=0;std::optional<RotationPivot> p;
                std::uint64_t cs=0;auto start=std::chrono::steady_clock::now();
                for(int i=0;i<iters;++i)cs+=ref_apply("OK 0",ready,o,off,p,ang)?1:0;
                return std::pair{std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),cs};
            };
            auto run_opt=[&] {
                EntityStream stream(true);std::uint64_t cs=0;auto start=std::chrono::steady_clock::now();
                for(int i=0;i<iters;++i)cs+=stream.apply_list("OK 0")?1:0;
                return std::pair{std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),cs};
            };
            auto a=run_ref(),b=run_opt(),b2=run_opt(),a2=run_ref();
            CHECK(a.second==b.second && a.second==b2.second && a.second==a2.second);
            std::cout<<"empty entity list ("<<iters<<" calls): reference "<<a.first<<"/"<<a2.first<<" ms, optimized "<<b.first<<"/"<<b2.first<<" ms; checksum "<<a.second<<" (not FPS)\n";
        }
        // 2) Active rotated 128-voxel tree entity during chunk streaming: 2,000 calls.
        {
            constexpr int iters=2000;
            const std::string line="OK 1 7 3 10 20 30 0 0 128 0 1 0 0 0 -0.45";
            std::ostringstream pg;pg<<"OK 7 3 0 128 128";
            for(int y=0;y<16;++y)for(int z=0;z<4;++z)for(int x=0;x<2;++x)pg<<' '<<x<<' '<<y<<' '<<z<<" 7";
            EntityStream base(true);CHECK(base.apply_list(line) && base.next_page() && base.apply_page(pg.str()));
            auto seed=base.snapshot().at(0);
            auto run_ref=[&] {
                auto ready=seed;Vec3 o=seed->origin();double off=seed->offset_y(),ang=seed->rotation_angle();auto p=seed->rotation_pivot();
                std::uint64_t cs=0;auto start=std::chrono::steady_clock::now();
                for(int i=0;i<iters;++i) {CHECK(ref_apply(line,ready,o,off,p,ang));cs+=ready->cells().size()+std::uint64_t(ready->intersects_cell({10,22,30}));}
                return std::pair{std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),cs};
            };
            auto run_opt=[&] {
                EntityStream s=base;std::uint64_t cs=0;auto start=std::chrono::steady_clock::now();
                for(int i=0;i<iters;++i) {CHECK(s.apply_list(line));auto snap=s.snapshot();cs+=snap[0]->cells().size()+std::uint64_t(snap[0]->intersects_cell({10,22,30}));}
                return std::pair{std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),cs};
            };
            auto a=run_ref(),b=run_opt(),b2=run_opt(),a2=run_ref();
            CHECK(a.second==b.second && a.second==b2.second && a.second==a2.second);
            std::cout<<"rotated entity list ("<<iters<<" calls): reference "<<a.first<<"/"<<a2.first<<" ms, optimized "<<b.first<<"/"<<b2.first<<" ms; checksum "<<a.second<<" (not FPS)\n";
        }
        return 0;
    }
    EntityStream s;
    CHECK(!s.apply_list(""));
    CHECK(!s.apply_list("OK 0 extra"));
    CHECK(s.apply_list("  OK\t0\r\n") && s.complete() && s.snapshot().empty());
    CHECK(!s.apply_list("OK 1 1 1 0 0 0 nan 0 2"));
    CHECK(!s.apply_list("OK 1 -1 1 0 0 0 0 0 2"));
    CHECK(!s.apply_list("OK 2 1 1 0 0 0 0 0 2 1 1 0 0 0 0 0 2"));
    CHECK(s.apply_list("OK 1 1 11 15 100 0 0.25 -3 130"));
    CHECK(s.snapshot().empty());
    CHECK(s.next_page()=="ENTITY_PAGE 1 11 0 128");
    CHECK(!s.next_page());
    CHECK(!s.apply_page("OK 1 11 0 1 130 0 0 0 7 extra"));
    std::ostringstream page;page<<"OK 1 11 0 128 130";
    for(int i=0;i<128;++i)page<<' '<<i<<" 0 0 7";
    CHECK(s.apply_page(page.str()));CHECK(s.snapshot().empty());
    // Pose updates during download are applied when the complete geometry arrives.
    CHECK(s.apply_list("OK 1 1 11 15 99 0 0.5 -5 130"));
    CHECK(s.next_page()=="ENTITY_PAGE 1 11 128 128");
    CHECK(!s.apply_page("OK 1 11 128 2 130 128 0 0 7 128 0 0 7")); // duplicate
    CHECK(s.apply_page("OK 1 11 128 2 130 128 0 0 7 129 0 0 7"));
    auto before=s.snapshot();CHECK(before.size()==1 && before[0]->cells().size()==130);
    CHECK(before[0]->origin()==Vec3(15,99,0) && before[0]->offset_y()==.5);
    CHECK(before[0]->initial_pose() && before[0]->initial_pose()->first==Vec3(15,100,0) && before[0]->initial_pose()->second==.25);
    CHECK(s.apply_list("OK 1 1 11 15 98 0 0.75 -1 130"));
    auto after=s.snapshot();CHECK(after.size()==1 && after[0]->origin().y==98);
    CHECK(before[0]->origin().y==99 && &before[0]->cells()==&after[0]->cells());
    CHECK(!s.apply_list("OK 1 1 11 15 98 0 0 0 129"));
    CHECK(s.snapshot()[0]->origin().y==98);
    CHECK(s.apply_list("OK 1 1 12 15 98 0 0 0 2"));
    CHECK(s.snapshot().empty());CHECK(s.next_page()=="ENTITY_PAGE 1 12 0 128");
    CHECK(s.apply_page("ERR stale") && s.refresh_needed());CHECK(!s.next_page());
    CHECK(s.apply_list("OK 1 1 13 15 98 0 0 0 2"));
    CHECK(s.next_page()=="ENTITY_PAGE 1 13 0 128");
    CHECK(s.apply_page("OK 1 13 0 2 2 0 0 0 6 1 0 0 7"));
    CHECK(s.snapshot().size()==1 && s.snapshot()[0]->revision()==13);
    CHECK(s.apply_list("OK 1 9 99 0 0 0 0 0 1"));
    CHECK(s.next_page()=="ENTITY_PAGE 9 99 0 128");
    CHECK(s.apply_list("OK 1 9 100 0 0 0 0 0 1"));
    CHECK(!s.next_page()); // Drain the old response before requesting the new revision.
    CHECK(s.apply_page("OK 9 99 0 1 1 0 0 0 7"));
    CHECK(s.snapshot().empty() && s.next_page()=="ENTITY_PAGE 9 100 0 128");
    CHECK(s.apply_page("OK 9 100 0 1 1 0 0 0 7"));
    CHECK(s.apply_list("OK 0") && s.snapshot().empty() && !s.next_page());
    CHECK(before[0]->cells().size()==130); // Published snapshots survive removal.
    // v10 carries rotation separately from geometry, including updates while
    // geometry pages are still in flight.
    EntityStream a(true);
    CHECK(!a.apply_list("OK 1 4 8 0 100 0 0 0 2 0 1 1 0 0 nan"));
    CHECK(!a.apply_list("OK 1 4 8 0 100 0 0 0 2 0 1 1 0 0 .5"));
    CHECK(!a.apply_list("OK 1 4 8 0 100 0 0 0 2 0 1 1 0 100 -.5"));
    CHECK(!a.apply_list("OK 1 4 8 0 100 0 .5 0 2 0 1 1 0 0 -.5"));
    CHECK(a.apply_list("OK 1 4 8 0 100 0 0 0 2 0 1 1 0 0 -.2"));
    CHECK(a.next_page()=="ENTITY_PAGE 4 8 0 128");
    CHECK(a.apply_list("OK 1 4 8 0 100 0 0 0 2 0 1 1 0 0 -.4"));
    CHECK(a.apply_page("OK 4 8 0 2 2 0 0 0 7 1 0 0 7"));
    auto angle_before=a.snapshot();CHECK(angle_before.size()==1 && angle_before[0]->rotation_pivot());
    CHECK(angle_before[0]->rotation_angle()==-.4);
    CHECK(a.apply_list("OK 1 4 8 0 100 0 0 0 2 0 1 1 0 0 -.4"));
    CHECK(a.snapshot()[0].get()==angle_before[0].get());
    CHECK(a.apply_list("OK 1 4 8 0 100 0 0 0 2 0 1 1 0 0 -.6"));
    auto angle_after=a.snapshot();CHECK(angle_after[0]->rotation_angle()==-.6 && angle_before[0]->rotation_angle()==-.4);
    CHECK(&angle_before[0]->cells()==&angle_after[0]->cells());
    CHECK(!a.apply_list("OK 1 4 8 0 100 0 0 0 2 -1 0 0 0 0 .5"));
    CHECK(a.snapshot()[0]->rotation_angle()==-.6);
    CHECK(a.apply_list("OK 1 4 8 0 100 0 .25 -1 2 -1 0 0 0 0 0"));
    CHECK(!a.snapshot()[0]->rotation_pivot() && a.snapshot()[0]->offset_y()==.25);
    std::cout<<"Revision-safe paginated entity snapshots and independent poses verified\n";
}
