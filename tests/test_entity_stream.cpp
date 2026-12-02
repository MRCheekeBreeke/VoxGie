#include "voxgie/entity_stream.hpp"
#include <cstdlib>
#include <iostream>
#include <sstream>
#define CHECK(x) do {if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}}while(0)
using namespace voxgie;
int main() {
    EntityStream s;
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
    CHECK(a.apply_list("OK 1 4 8 0 100 0 0 0 2 0 1 1 0 0 -.6"));
    auto angle_after=a.snapshot();CHECK(angle_after[0]->rotation_angle()==-.6 && angle_before[0]->rotation_angle()==-.4);
    CHECK(&angle_before[0]->cells()==&angle_after[0]->cells());
    CHECK(!a.apply_list("OK 1 4 8 0 100 0 0 0 2 -1 0 0 0 0 .5"));
    CHECK(a.snapshot()[0]->rotation_angle()==-.6);
    CHECK(a.apply_list("OK 1 4 8 0 100 0 .25 -1 2 -1 0 0 0 0 0"));
    CHECK(!a.snapshot()[0]->rotation_pivot() && a.snapshot()[0]->offset_y()==.25);
    std::cout<<"Revision-safe paginated entity snapshots and independent poses verified\n";
}
