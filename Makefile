# The CMake build supplies the pinned TLS and other dependencies.  Keep the
# convenience entry points on the same build graph rather than duplicating it.
CMAKE ?= cmake
BUILD_DIR ?= build/make
CMAKE_FLAGS ?= -DCMAKE_BUILD_TYPE=Release -DVOXGIE_BUILD_GAME=OFF
.PHONY: all test clean
all:
	$(CMAKE) -S . -B $(BUILD_DIR) $(CMAKE_FLAGS)
	$(CMAKE) --build $(BUILD_DIR)
test: all
	ctest --test-dir $(BUILD_DIR) --output-on-failure
clean:
	$(CMAKE) -E rm -rf $(BUILD_DIR)
