CXX ?= c++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -Iinclude
CORE = src/structural_load.cpp src/rotation_motion.cpp src/world.cpp src/protocol.cpp src/storage.cpp src/rigid_body.cpp src/body_storage.cpp
CORE_HEADERS = include/voxgie/structural_load.hpp include/voxgie/rotation_motion.hpp include/voxgie/body_storage.hpp include/voxgie/rigid_body.hpp
.PHONY: all test clean
all: build/voxgie_server build/voxgie_client build/voxgie_viewer
build:
	mkdir -p build
build/voxgie_server: src/server_main.cpp src/server.cpp src/scene.cpp src/fragments.cpp src/water.cpp $(CORE) $(CORE_HEADERS) include/voxgie/scene.hpp include/voxgie/fragments.hpp include/voxgie/water.hpp include/voxgie/server.hpp include/voxgie/net.hpp include/voxgie/world.hpp include/voxgie/protocol.hpp include/voxgie/storage.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) src/server_main.cpp src/server.cpp src/scene.cpp src/fragments.cpp src/water.cpp $(CORE) -o $@
build/voxgie_physics_test_server: src/server_main.cpp src/server.cpp src/scene.cpp src/fragments.cpp src/water.cpp $(CORE) $(CORE_HEADERS) include/voxgie/scene.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -DVOXGIE_TEST_PHYSICS src/server_main.cpp src/server.cpp src/scene.cpp src/fragments.cpp src/water.cpp $(CORE) -o $@
build/voxgie_client: src/client.cpp include/voxgie/net.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -o $@
build/voxgie_viewer: src/viewer.cpp src/world.cpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) src/viewer.cpp src/world.cpp -o $@
build/voxgie_tests: tests/test_core.cpp $(CORE) $(CORE_HEADERS) include/voxgie/world.hpp include/voxgie/protocol.hpp include/voxgie/storage.hpp include/voxgie/chunk_order.hpp include/voxgie/cache_prune.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_core.cpp $(CORE) -o $@
build/voxgie_entity_replica_tests: tests/test_entity_replica.cpp src/entity_replica.cpp src/rigid_body.cpp src/world.cpp include/voxgie/entity_replica.hpp include/voxgie/rigid_body.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_entity_replica.cpp src/entity_replica.cpp src/rigid_body.cpp src/world.cpp -o $@
build/voxgie_entity_stream_tests: tests/test_entity_stream.cpp src/entity_stream.cpp src/entity_replica.cpp src/rigid_body.cpp src/world.cpp include/voxgie/entity_stream.hpp include/voxgie/entity_replica.hpp include/voxgie/rigid_body.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_entity_stream.cpp src/entity_stream.cpp src/entity_replica.cpp src/rigid_body.cpp src/world.cpp -o $@
build/voxgie_entity_mesh_tests: tests/test_entity_mesh.cpp src/entity_mesh.cpp src/entity_replica.cpp src/rigid_body.cpp src/world.cpp include/voxgie/entity_mesh.hpp include/voxgie/entity_replica.hpp include/voxgie/rigid_body.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_entity_mesh.cpp src/entity_mesh.cpp src/entity_replica.cpp src/rigid_body.cpp src/world.cpp -o $@
build/voxgie_entity_interpolation_tests: tests/test_entity_interpolation.cpp src/entity_interpolation.cpp src/entity_replica.cpp src/rigid_body.cpp src/world.cpp include/voxgie/entity_interpolation.hpp include/voxgie/entity_replica.hpp include/voxgie/rigid_body.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_entity_interpolation.cpp src/entity_interpolation.cpp src/entity_replica.cpp src/rigid_body.cpp src/world.cpp -o $@
build/voxgie_scene_tests: tests/test_scene.cpp src/scene.cpp src/fragments.cpp src/water.cpp $(CORE) $(CORE_HEADERS) include/voxgie/scene.hpp include/voxgie/fragments.hpp include/voxgie/water.hpp include/voxgie/storage.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_scene.cpp src/scene.cpp src/fragments.cpp src/water.cpp $(CORE) -o $@
build/voxgie_fragment_tests: tests/test_fragments.cpp src/fragments.cpp src/rigid_body.cpp src/world.cpp include/voxgie/fragments.hpp include/voxgie/rigid_body.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_fragments.cpp src/fragments.cpp src/rigid_body.cpp src/world.cpp -o $@
build/voxgie_body_storage_tests: tests/test_body_storage.cpp $(CORE) include/voxgie/body_storage.hpp include/voxgie/rigid_body.hpp include/voxgie/storage.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_body_storage.cpp $(CORE) -o $@
build/voxgie_transaction_tests: tests/test_transaction.cpp $(CORE) $(CORE_HEADERS) include/voxgie/storage.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_transaction.cpp $(CORE) -o $@
build/voxgie_rotation_motion_tests: tests/test_rotation_motion.cpp src/rotation_motion.cpp src/rigid_body.cpp src/world.cpp include/voxgie/rotation_motion.hpp include/voxgie/rigid_body.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_rotation_motion.cpp src/rotation_motion.cpp src/rigid_body.cpp src/world.cpp -o $@
build/voxgie_structural_load_tests: tests/test_structural_load.cpp src/structural_load.cpp src/fragments.cpp src/rigid_body.cpp src/world.cpp include/voxgie/structural_load.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_structural_load.cpp src/structural_load.cpp src/fragments.cpp src/rigid_body.cpp src/world.cpp -o $@
build/voxgie_rigid_body_tests: tests/test_rigid_body.cpp src/rigid_body.cpp src/world.cpp include/voxgie/rigid_body.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_rigid_body.cpp src/rigid_body.cpp src/world.cpp -o $@
build/voxgie_light_tests: tests/test_light.cpp src/light.cpp src/world.cpp include/voxgie/light.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_light.cpp src/light.cpp src/world.cpp -o $@
build/voxgie_water_tests: tests/test_water.cpp src/water.cpp src/world.cpp include/voxgie/water.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_water.cpp src/water.cpp src/world.cpp -o $@
build/voxgie_biome_tests: tests/test_biomes.cpp src/world.cpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_biomes.cpp src/world.cpp -o $@
build/voxgie_mesh_tests: tests/test_mesh.cpp src/mesh.cpp src/world.cpp include/voxgie/mesh.hpp include/voxgie/ambient.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_mesh.cpp src/mesh.cpp src/world.cpp -o $@
build/voxgie_player_tests: tests/test_player.cpp src/player.cpp include/voxgie/player.hpp include/voxgie/world.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_player.cpp src/player.cpp -o $@
test: all build/voxgie_physics_test_server build/voxgie_structural_load_tests build/voxgie_rotation_motion_tests build/voxgie_entity_interpolation_tests build/voxgie_entity_mesh_tests build/voxgie_entity_stream_tests build/voxgie_entity_replica_tests build/voxgie_scene_tests build/voxgie_fragment_tests build/voxgie_body_storage_tests build/voxgie_rigid_body_tests build/voxgie_transaction_tests build/voxgie_tests build/voxgie_player_tests build/voxgie_mesh_tests build/voxgie_biome_tests build/voxgie_water_tests build/voxgie_light_tests
	./build/voxgie_tests
	./build/voxgie_entity_replica_tests
	./build/voxgie_entity_stream_tests
	./build/voxgie_entity_interpolation_tests
	./build/voxgie_entity_mesh_tests
	./build/voxgie_scene_tests
	./build/voxgie_fragment_tests
	./build/voxgie_body_storage_tests
	./build/voxgie_rigid_body_tests
	./build/voxgie_structural_load_tests
	./build/voxgie_rotation_motion_tests
	./build/voxgie_transaction_tests
	./build/voxgie_biome_tests
	./build/voxgie_water_tests
	./build/voxgie_light_tests
	./build/voxgie_player_tests
	./build/voxgie_mesh_tests
	python3 tests/test_physics_disabled.py ./build/voxgie_server
	python3 tests/test_scene_server.py ./build/voxgie_physics_test_server
	python3 tests/test_rotation_server.py ./build/voxgie_physics_test_server
	python3 tests/test_entities_server.py ./build/voxgie_physics_test_server
	python3 tests/test_transaction_server.py ./build/voxgie_server
	python3 tests/test_network.py ./build/voxgie_server ./build/voxgie_client
clean:
	rm -rf build
