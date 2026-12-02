#include "voxgie/world.hpp"
#include "voxgie/protocol.hpp"
#include <cstdlib>
#include <iostream>
#define CHECK(x) do { if (!(x)) { std::cerr << "FAIL " << __FILE__ << ':' << __LINE__ << " " << #x << '\n'; std::exit(1); } } while (0)
int main() {
    using namespace voxgie;
    for (std::int64_t n = -1000; n <= 1000; ++n) {
        auto a = address_of({n, n, n});
        CHECK(a.x >= 0 && a.x < chunk_edge);
        CHECK(a.chunk.x * chunk_edge + a.x == n);
        CHECK(a.chunk.y * chunk_edge + a.y == n);
        CHECK(a.chunk.z * chunk_edge + a.z == n);
    }
    auto a = address_of({-1,-16,-17});
    CHECK((a.chunk == Vec3{-1,-1,-2})); CHECK(a.x == 15 && a.y == 0 && a.z == 15);
    World w(1); Vec3 p{-17, 100, 32};
    CHECK(w.get(p) == air); CHECK(w.set(p, stone)); CHECK(w.get(p) == stone);
    auto c = w.chunk(address_of(p).chunk); a = address_of(p); CHECK(c[index(a.x,a.y,a.z)] == stone);
    CHECK(!w.set({100, 100, 100}, stone)); CHECK(!w.set(p, 4));
    CHECK(!w.set({coordinate_limit + 1, 0, 0}, stone));
    CHECK(handle_request(w, "HELLO") == "OK VOXGIE 2\n");
    CHECK(handle_request(w, "GET -17 100 32") == "OK 3\n");
    CHECK(handle_request(w, "SET 0 0 0 -1") == "ERR material\n");
    CHECK(handle_request(w, "GET 1x 2 3") == "ERR arguments\n");
    CHECK(handle_request(w, "GET 1 2 3 extra") == "ERR arguments\n");
    CHECK(handle_request(w, "CHUNK 999999999999999999 0 0") == "ERR range\n");
    CHECK(handle_request(w, "CHUNK -2 6 2").size() == 3 + chunk_volume * 2 + 1);
    CHECK(w.revision({-2,6,2}) == 1); CHECK(handle_request(w, "REVISION") == "OK 1\n");
    CHECK(handle_request(w, "CHUNK_IF -2 6 2 1") == "SAME\n");
    auto changed = handle_request(w, "CHUNK_IF -2 6 2 -1");
    CHECK(changed.starts_with("OK 1 ") && changed.size() == 5 + chunk_volume * 2 + 1);
    CHECK(w.set(p, stone)); CHECK(w.revision({-2,6,2}) == 1);
    CHECK(w.set(p, air)); CHECK(w.revision({-2,6,2}) == 2); CHECK(handle_request(w, "REVISION") == "OK 2\n");
    CHECK(handle_request(w, "CHUNK_IF -2 6 2 1").starts_with("OK 2 "));
    CHECK(handle_request(w, "CHANGES 1") == "OK 2 1 -2 6 2\n");
    CHECK(handle_request(w, "CHANGES 3") == "ERR range\n");
    World journal;
    for(std::size_t i=0;i<change_history_limit+2;++i) CHECK(journal.set({0,100,0}, i%2 ? stone : dirt));
    CHECK(handle_request(journal, "CHANGES 0").starts_with("RESET "));
    CHECK(handle_request(journal, "CHANGES 1025").starts_with("OK 1026 1 "));
    CHECK(handle_request(w, "CHUNK_IF -2 6 2 -2") == "ERR arguments\n");
    CHECK(valid_voxel_position({-coordinate_limit,0,0})); CHECK(!valid_voxel_position({coordinate_limit,0,0}));
    CHECK(valid_chunk_position({-32,0,0})); CHECK(!valid_chunk_position({32,0,0}));
    World w2; CHECK(w2.get({123, 4, -99}) == generated_voxel({123, 4, -99}));
    for (std::int64_t cy = -5; cy <= 5; ++cy) for (std::int64_t cx : {-32, -2, 0, 1, 31}) {
        Vec3 pos{cx, cy, -2}; auto data = w2.chunk(pos);
        for (int y = 0; y < chunk_edge; ++y) for (int z = 0; z < chunk_edge; ++z) for (int x = 0; x < chunk_edge; ++x)
            CHECK(data[index(x,y,z)] == generated_voxel({pos.x * chunk_edge + x, pos.y * chunk_edge + y, pos.z * chunk_edge + z}));
    }
    std::cout << "Core tests passed\n";
}
