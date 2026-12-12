#include "voxgie/rigid_body.hpp"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <unordered_set>
#include <random>
#include <algorithm>
#define CHECK(x) do{if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}}while(0)
using namespace voxgie;
int main() {
    std::unordered_map<Vec3,StructureCell,Vec3Hash> field;
    for(int y=0;y<5;++y)field[{15,y,0}]=StructureCell::rigid;
    field[{16,4,0}]=StructureCell::rigid;field[{17,4,0}]=StructureCell::rigid;
    auto query=[&](Vec3 p){auto it=field.find(p);return it==field.end()?StructureCell::empty:it->second;};
    auto loose=find_structure({15,0,0},query,100);
    CHECK(loose.status==StructureStatus::detached && loose.cells.size()==7);
    CHECK(find_structure({15,0,0},query,6).status==StructureStatus::limit);
    CHECK(find_structure({15,0,0},query,0).status==StructureStatus::limit);
    field[{15,-1,0}]=StructureCell::anchor;
    CHECK(find_structure({15,0,0},query,100).status==StructureStatus::supported);
    field[{15,-1,0}]=StructureCell::unknown;
    CHECK(find_structure({15,0,0},query,100).status==StructureStatus::unknown);
    field[{16,-1,0}]=StructureCell::anchor;
    CHECK(find_structure({15,0,0},query,100).status==StructureStatus::unknown); // not touching rigid component
    field[{16,3,0}]=StructureCell::anchor;
    CHECK(find_structure({15,0,0},query,100).status==StructureStatus::supported); // support beats unknown
    CHECK(find_structure({coordinate_limit-1,4,0},[](Vec3){return StructureCell::rigid;},1).status==StructureStatus::limit);
    CHECK(find_structure({coordinate_limit,0,0},query,100).status==StructureStatus::unknown);
    CHECK(find_structure({coordinate_limit-1,4,0},[](Vec3 p){return p.x==coordinate_limit-1 && p.y==4 && p.z==0?StructureCell::rigid:StructureCell::empty;},10).status==StructureStatus::unknown);

    // The traversal queue and visited table must remain bounded even when a
    // caller asks for far more cells than a voxel body can contain.
    CHECK(find_structure({0,400,0},[](Vec3){return StructureCell::rigid;},
                         std::numeric_limits<std::size_t>::max()).status==StructureStatus::limit);

    // Splitting must preserve all 12 material bits, including IDs whose bit 8
    // was previously confused with the visitation flag.
    {
        const Voxel previous=runtime_max_material();set_runtime_max_material(4095);
        for(Voxel mat:{Voxel(256),Voxel(511),Voxel(1024),Voxel(4095)}) {
            auto wide=VoxelBody::create({0,400,0},{{{0,0,0},mat},{{1,0,0},stone},{{2,0,0},mat}});CHECK(wide);
            auto split=wide->edited({{{1,0,0},air}});CHECK(split && split->size()==2);
            for(const auto& part:*split) {CHECK(part.cells().size()==1);CHECK(part.cells().begin()->second==mat);}
        }
        set_runtime_max_material(previous);
    }

    // Cracks are edges, not removed cells: the solver must not cross a failed
    // face, but may still reach an anchor through a different intact path.
    {
        auto q=[](Vec3 p) {
            if(p==Vec3{0,399,0})return StructureCell::anchor;
            if(p.y==400 && p.z==0 && p.x>=0 && p.x<=2)return StructureCell::rigid;
            return StructureCell::empty;
        };
        const auto broken=*make_voxel_bond({0,400,0},{1,400,0});
        auto connected=[&](Vec3 a,Vec3 b){return *make_voxel_bond(a,b)!=broken;};
        auto detached=find_structure({2,400,0},q,100,connected);
        CHECK(detached.status==StructureStatus::detached && detached.cells.size()==2);
        CHECK(find_structure({2,400,0},q,100).status==StructureStatus::supported);
        auto alternate=[&](Vec3 p) {
            if((p==Vec3{0,401,0}) || (p==Vec3{1,401,0}))return StructureCell::rigid;
            return q(p);
        };
        CHECK(find_structure({2,400,0},alternate,100,connected).status==StructureStatus::supported);
    }

    // Callbacks may invoke the solver recursively; inner scratch must not
    // clobber the partially traversed outer component (also after exceptions).
    {
        bool nested=false;
        auto inner=[](Vec3 p){return p==Vec3{20,400,0}?StructureCell::rigid:StructureCell::empty;};
        auto outer=[&](Vec3 p) {
            if(p==Vec3{1,400,0} && !nested) {
                nested=true;
                auto result=find_structure({20,400,0},inner,10);
                CHECK(result.status==StructureStatus::detached && result.cells.size()==1);
            }
            return p.y==400 && p.z==0 && p.x>=0 && p.x<4?StructureCell::rigid:StructureCell::empty;
        };
        auto result=find_structure({0,400,0},outer,10);
        CHECK(nested && result.status==StructureStatus::detached && result.cells.size()==4);
    }

    std::vector<BodyCell> voxels;
    for(int y=0;y<5;++y)voxels.push_back({{0,y,0},oak_bark});
    voxels.push_back({{1,4,0},oak_wood});voxels.push_back({{2,4,0},oak_leaves});
    auto body=VoxelBody::create({15,20,0},voxels);CHECK(body && body->cells().size()==7);
    CHECK(!VoxelBody::create({0,0,0},{{{0,0,0},oak_wood},{{2,0,0},oak_wood}}));
    CHECK(!VoxelBody::create({0,0,0},{{{0,0,0},oak_wood},{{0,0,0},stone}}));
    CHECK(!VoxelBody::create({coordinate_limit-1,0,0},{{{1,0,0},stone}}));
    CHECK(!VoxelBody::create({0,0,0},{{{0,0,0},air}}));
    auto floor=[](Vec3 p){return p.y<=0;};
    bool landed=false;bool fractional=false;
    for(int i=0;i<200;++i) {
        landed=body->fall(.05,floor);
        if(body->offset_y()>0 && body->offset_y()<1)fractional=true;
        for(auto [p,v]:body->cells()) { (void)v; CHECK(body->origin().y+p.y>=1); }
        if(landed)break;
    }
    CHECK(landed && fractional && body->origin().y==1 && body->offset_y()==0 && body->velocity_y()==0);
    double contact_speed=-1;
    CHECK(body->fall(.05,floor,&contact_speed) && contact_speed==0); // no repeated impact at rest
    auto impact=VoxelBody::create({0,2,0},{{{0,0,0},stone}});CHECK(impact);
    contact_speed=-1;
    for(int i=0;i<100 && !impact->fall(.05,floor,&contact_speed);++i)CHECK(contact_speed==0);
    CHECK(impact->origin().y==1 && std::abs(contact_speed-14.0)<1e-6);
    CHECK(impact->fall(.05,floor,&contact_speed) && contact_speed==0);
    contact_speed=99;CHECK(!impact->fall(-1,floor,&contact_speed) && contact_speed==0);
    auto midstep=VoxelBody::restore({0,1,0},{{{0,0,0},stone}},.1,-10);CHECK(midstep);
    CHECK(midstep->fall(.05,floor,&contact_speed));
    CHECK(std::abs(contact_speed-std::sqrt(100.0+2*VoxelBody::fall_gravity*.1))<1e-9);
    auto terminal=VoxelBody::restore({0,1,0},{{{0,0,0},stone}},.1,-100);CHECK(terminal);
    CHECK(terminal->fall(.05,floor,&contact_speed) && contact_speed==100);
    CHECK(body->fall(.05,floor)); // resting, not sinking
    CHECK(!body->fall(std::numeric_limits<double>::quiet_NaN(),floor));
    CHECK(!body->fall(-1,floor));
    auto no_obstacle=[](Vec3){return false;};
    auto moving=VoxelBody::create({15,20,0},voxels);CHECK(moving);moving->fall(.05,no_obstacle);
    auto pieces=moving->edited({{{0,2,0},air}});CHECK(pieces && pieces->size()==2);
    CHECK(moving->cells().size()==7 && (*pieces)[0].cells().size()+(*pieces)[1].cells().size()==6);
    for(auto& p:*pieces) {CHECK(p.velocity_y()==moving->velocity_y());CHECK(p.offset_y()==moving->offset_y());CHECK(p.origin()==moving->origin());}
    // Material replacement and adding an isolated voxel create editable bodies,
    // never converting the structure to independent individual falling grains.
    auto edited=moving->edited({{{0,3,0},stone},{{10,0,0},blue_lamp}});CHECK(edited && edited->size()==2);
    CHECK((*edited)[0].cells().size()+(*edited)[1].cells().size()==8);
    CHECK(!moving->edited({{{0,0,0},air},{{0,0,0},stone}}));
    CHECK(!moving->edited({{{0,0,0},Voxel(max_material+1)}}));
    CHECK(moving->cells().size()==7);
    std::vector<BodyCell> erase;for(auto [p,v]:moving->cells()){(void)v;erase.push_back({p,air});}
    auto empty=moving->edited(erase);CHECK(empty && empty->empty());
    // Unknown terrain is supplied as blocked. No tunnelling even at terminal speed.
    auto falling=VoxelBody::create({0,1000,0},{{{0,0,0},stone},{{1,0,0},stone}});CHECK(falling);
    for(int i=0;i<1000 && !falling->fall(.05,[](Vec3 p){return p.y<=30;});++i){}
    CHECK(falling->origin().y==31 && falling->offset_y()==0 && falling->velocity_y()==0);
    auto edge=VoxelBody::create({0,-vertical_coordinate_limit+1,0},{{{0,0,0},stone}});CHECK(edge);
    for(int i=0;i<20 && !edge->fall(.05,no_obstacle);++i){}
    CHECK(edge->origin().y==-vertical_coordinate_limit && edge->offset_y()==0);
    // Cutting random connected objects must partition every remaining voxel
    // exactly once, independent of insertion order and without changing parent.
    std::mt19937 rng(4163);
    for(int trial=0;trial<50;++trial) {
        std::vector<BodyCell> chain;
        for(int i=0;i<50;++i)chain.push_back({{i,0,0},i%2?Voxel(oak_bark):Voxel(oak_wood)});
        std::shuffle(chain.begin(),chain.end(),rng);auto parent=VoxelBody::create({-40,100,0},chain);CHECK(parent);
        std::vector<BodyCell> cuts;std::unordered_set<Vec3,Vec3Hash> removed;
        for(int i=0;i<50;++i)if(rng()%5==0){cuts.push_back({{i,0,0},air});removed.insert({i,0,0});}
        auto split=parent->edited(cuts);CHECK(split);
        std::unordered_map<Vec3,Voxel,Vec3Hash> recovered;
        for(const auto& part:*split) {
            std::vector<BodyCell> check;
            for(auto [p,v]:part.cells()){CHECK(recovered.emplace(p,v).second);check.push_back({p,v});}
            CHECK(VoxelBody::create(part.origin(),check));
        }
        CHECK(recovered.size()+removed.size()==chain.size());CHECK(parent->cells().size()==chain.size());
        for(const auto& c:chain)if(!removed.contains(c.position))CHECK(recovered.at(c.position)==c.material);
    }
    // A connected beam supported only at one end tips about the support
    // edge, retaining all materials and local voxel adjacency.
    auto mass=[](Voxel v)->std::uint64_t{return v==oak_leaves?100:600;};
    std::vector<BodyCell> beam;
    for(int x=0;x<6;++x)beam.push_back({{x,0,0},x==5?Voxel(oak_leaves):Voxel(oak_wood)});
    auto make_beam=[&]{return VoxelBody::create({0,200,0},beam);};
    auto support=[](Vec3 p){return p==Vec3{0,199,0};};
    auto tipping=make_beam();CHECK(tipping && tipping->topple(support,mass));CHECK(tipping->cells().size()==6);
    for(int x=0;x<6;++x)CHECK(tipping->cells().at({1,-x,0})==(x==5?oak_leaves:oak_wood));
    std::vector<BodyCell> rotated;for(auto [p,v]:tipping->cells())rotated.push_back({p,v});CHECK(VoxelBody::create(tipping->origin(),rotated));
    // Quarter turns rotate local damaged faces together with the geometry.
    std::vector<BodyCell> cracked_beam;
    for(int x=0;x<6;++x){cracked_beam.push_back({{x,0,0},oak_wood});cracked_beam.push_back({{x,1,0},oak_wood});}
    auto uncracked=VoxelBody::create({0,200,0},cracked_beam);CHECK(uncracked);
    auto original_face=*make_body_bond({2,0,0},{3,0,0});
    auto with_crack=uncracked->with_broken_bonds({original_face});CHECK(with_crack);
    CHECK(with_crack->topple(support,mass));
    auto turned_face=*make_body_bond({1,-2,0},{1,-3,0});
    CHECK(with_crack->broken_bonds().size()==1 && with_crack->broken_bonds().contains(turned_face));
    // A future animated turn can reserve the exact same conservative cells
    // which were collision-checked. Planning on a copy leaves the source intact.
    RotationSweep sweep;auto plan=make_beam();CHECK(plan);
    auto original=plan->cells();auto planned=*plan;
    CHECK(planned.topple(support,mass,1000000,&sweep));
    CHECK(plan->cells()==original && sweep.axis==0 && sweep.sign==1);
    CHECK((sweep.pivot==Vec3{1,0,0}));
    std::unordered_set<Vec3,Vec3Hash> swept(sweep.cells.begin(),sweep.cells.end());
    CHECK(swept.size()==sweep.cells.size());
    for(const auto& [p,v]:original){(void)v;CHECK(swept.contains({p.x,p.y+200,p.z}));}
    for(const auto& [p,v]:planned.cells()){(void)v;CHECK(swept.contains({p.x,p.y+200,p.z}));}
    // Sample interior points of each moving voxel through the arc: every
    // sampled world cell must belong to the conservative reservation.
    constexpr double pi=3.14159265358979323846;
    for(int step=0;step<=100;++step)for(const auto& [p,v]:original) {
        (void)v;double angle=-pi/2*step/100;
        for(double dx:{.01,.25,.5,.75,.99})for(double dy:{.01,.25,.5,.75,.99}) {
            double x=p.x+dx-1,y=p.y+dy;
            Vec3 q{static_cast<std::int64_t>(std::floor(1+x*std::cos(angle)-y*std::sin(angle))),
                   200+static_cast<std::int64_t>(std::floor(x*std::sin(angle)+y*std::cos(angle))),p.z};
            CHECK(swept.contains(q));
        }
    }
    // Short angular intervals can advance up to an obstacle even when the
    // legacy all-or-nothing 90 degree turn is rejected.
    auto pivot=plan->tipping_pivot(support,mass);CHECK(pivot && pivot->axis==0 && pivot->sign==1);
    auto ground_obstacle=[](Vec3 p){return p==Vec3{0,199,0} || p==Vec3{3,197,0};};
    std::vector<Vec3> partial{{19,20,21}};
    CHECK(plan->sweep_rotation(*pivot,0,-.1,ground_obstacle,100000,&partial)==RotationCheck::clear);
    CHECK(plan->sweep_rotation(*pivot,0,-pi/2,ground_obstacle,100000,&partial)==RotationCheck::blocked);
    auto saved_partial=partial;
    CHECK(plan->sweep_rotation(*pivot,0,-.1,support,1,&partial)==RotationCheck::limit);
    CHECK(partial==saved_partial && plan->cells()==original);
    CHECK(plan->sweep_rotation(*pivot,0,std::numeric_limits<double>::quiet_NaN(),support,100,&partial)==RotationCheck::invalid);
    CHECK(plan->sweep_rotation({1,1,{}},0,-.1,support,100,&partial)==RotationCheck::invalid);
    CHECK(plan->sweep_rotation({0,1,{std::numeric_limits<std::int64_t>::max(),0,0}},0,-.1,support,100,&partial)==RotationCheck::invalid);
    CHECK(partial==saved_partial);
    // A penetration smaller than the old sweep epsilon is still a collision.
    auto one=VoxelBody::create({0,200,0},{{{0,0,0},oak_wood}});CHECK(one);
    auto below=[](Vec3 p){return p.y<200;};
    CHECK(one->sweep_rotation({0,1,{0,0,0}},0,-1e-10,below,1000)==RotationCheck::blocked);
    auto repeat=*plan;RotationSweep again;
    CHECK(repeat.topple(support,mass,1000000,&again));CHECK(sweep.cells==again.cells);
    RotationSweep unchanged;unchanged.axis=17;unchanged.cells.push_back({19,20,21});
    auto rejected=*plan;CHECK(!rejected.topple(support,mass,10,&unchanged));
    CHECK(rejected.cells()==original && unchanged.axis==17 && unchanged.cells.size()==1);
    CHECK((unchanged.cells[0]==Vec3{19,20,21}));
    auto blocked_beam=make_beam();CHECK(blocked_beam);
    auto obstruction=[](Vec3 p){return p==Vec3{0,199,0} || p==Vec3{4,199,0};};
    CHECK(!blocked_beam->topple(obstruction,mass,1000000,&unchanged));
    CHECK(unchanged.axis==17 && unchanged.cells.size()==1);
    for(const auto& c:beam)CHECK(blocked_beam->cells().at(c.position)==c.material);
    CHECK(!blocked_beam->topple(support,mass,10)); // bounded sweep is atomic
    CHECK(!blocked_beam->topple([](Vec3){return false;},mass));
    CHECK(!blocked_beam->topple(support,[](Voxel){return std::uint64_t{0};}));
    auto centred=VoxelBody::create({0,200,0},{{{0,0,0},oak_wood},{{0,1,0},oak_wood}});CHECK(centred && !centred->topple(support,mass));
    // Rotation in the other horizontal axis and negative direction.
    std::vector<BodyCell> negative;for(int z=0;z>-6;--z)negative.push_back({{0,0,z},oak_wood});
    auto zbeam=VoxelBody::create({0,200,0},negative);CHECK(zbeam && zbeam->topple(support,mass));
    for(int z=0;z>-6;--z)CHECK(zbeam->cells().at({0,z,-1})==oak_wood);
    std::vector<BodyCell> neg_x,pos_z;
    for(int i=0;i<6;++i){neg_x.push_back({{-i,0,0},oak_wood});pos_z.push_back({{0,0,i},oak_wood});}
    auto xb=VoxelBody::create({0,200,0},neg_x),zb=VoxelBody::create({0,200,0},pos_z);
    CHECK(xb && zb && xb->topple(support,mass) && zb->topple(support,mass));
    for(int i=0;i<6;++i){CHECK(xb->cells().at({-1,-i,0})==oak_wood);CHECK(zb->cells().at({0,-i,1})==oak_wood);}
    auto check_sweep=[&](const std::vector<BodyCell>& shape,int expected_axis,int expected_sign) {
        auto source=VoxelBody::create({0,200,0},shape);CHECK(source);auto turned=*source;
        RotationSweep result;CHECK(turned.topple(support,mass,1000000,&result));
        CHECK(result.axis==expected_axis && result.sign==expected_sign);
        std::unordered_set<Vec3,Vec3Hash> cells(result.cells.begin(),result.cells.end());
        auto edge=expected_axis==0?result.pivot.x:result.pivot.z;
        for(int step=0;step<=100;++step)for(const auto& voxel:shape) {
            const auto p=voxel.position;double angle=-expected_sign*pi/2*step/100;
            for(double dx:{.01,.5,.99})for(double dy:{.01,.5,.99}) {
                double horizontal=double(expected_axis==0?p.x:p.z)+dx-edge;
                double vertical=double(p.y)+dy-result.pivot.y;
                auto h=edge+static_cast<std::int64_t>(std::floor(horizontal*std::cos(angle)-vertical*std::sin(angle)));
                auto y=200+result.pivot.y+static_cast<std::int64_t>(std::floor(horizontal*std::sin(angle)+vertical*std::cos(angle)));
                Vec3 q=expected_axis==0?Vec3{h,y,p.z}:Vec3{p.x,y,h};CHECK(cells.contains(q));
            }
        }
    };
    check_sweep(beam,0,1);check_sweep(neg_x,0,-1);check_sweep(pos_z,2,1);check_sweep(negative,2,-1);
    // Each short interval's bounds cover samples throughout that interval,
    // for either sign and either horizontal plane, including reversed ranges.
    auto check_intervals=[&](const std::vector<BodyCell>& shape,int axis,int sign) {
        auto source=VoxelBody::create({0,200,0},shape);CHECK(source);
        auto pv=source->tipping_pivot(support,mass);CHECK(pv && pv->axis==axis && pv->sign==sign);
        auto edge=axis==0?pv->pivot.x:pv->pivot.z;
        for(int interval=0;interval<12;++interval) {
            double a=-sign*pi*interval/24,b=-sign*pi*(interval+1)/24;
            std::vector<Vec3> forward,reverse;
            CHECK(source->sweep_rotation(*pv,a,b,[](Vec3){return false;},100000,&forward)==RotationCheck::clear);
            CHECK(source->sweep_rotation(*pv,b,a,[](Vec3){return false;},100000,&reverse)==RotationCheck::clear);
            CHECK(forward==reverse);
            std::unordered_set<Vec3,Vec3Hash> covered(forward.begin(),forward.end());
            for(int sample=0;sample<=20;++sample)for(const auto& voxel:shape) {
                auto p=voxel.position;double t=a+(b-a)*sample/20;
                for(double dx:{.01,.5,.99})for(double dy:{.01,.5,.99}) {
                    double h=double(axis==0?p.x:p.z)+dx-edge,y=double(p.y)+dy-pv->pivot.y;
                    auto hh=edge+static_cast<std::int64_t>(std::floor(h*std::cos(t)-y*std::sin(t)));
                    auto yy=200+pv->pivot.y+static_cast<std::int64_t>(std::floor(h*std::sin(t)+y*std::cos(t)));
                    Vec3 world=axis==0?Vec3{hh,yy,p.z}:Vec3{p.x,yy,hh};CHECK(covered.contains(world));
                }
            }
        }
    };
    check_intervals(beam,0,1);check_intervals(neg_x,0,-1);check_intervals(pos_z,2,1);check_intervals(negative,2,-1);
    auto boundary=VoxelBody::create({0,-vertical_coordinate_limit+1,0},beam);CHECK(boundary);
    auto lower_support=[](Vec3 p){return p==Vec3{0,-vertical_coordinate_limit,0};};
    CHECK(!boundary->topple(lower_support,mass));
    for(const auto& c:beam)CHECK(boundary->cells().at(c.position)==c.material);
    auto in_flight=make_beam();CHECK(in_flight);in_flight->fall(.05,no_obstacle);
    CHECK(!in_flight->topple(support,mass));
    auto high=VoxelBody::create({0,vertical_coordinate_limit-1,0},{{{0,0,0},stone}});CHECK(high);
    high->fall(.05,no_obstacle);CHECK(high->offset_y()>0);
    CHECK(!high->edited({{{1,1,0},stone}})); // fractional top would leave the world
    std::cout<<"Bounded connected structures, voxel edits, splitting and axis-aligned falling verified\n";
}
