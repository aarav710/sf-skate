CXX      ?= clang++
.DEFAULT_GOAL := sfskate
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter
CXXFLAGS += $(shell pkg-config --cflags raylib)
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
LDFLAGS  += $(shell pkg-config --libs raylib) -framework OpenGL -framework Cocoa -framework IOKit -framework CoreVideo
else
LDFLAGS  += $(shell pkg-config --libs raylib) -lGL -lm -lpthread -ldl -lrt -lX11
endif

SRC := $(wildcard src/*.cpp)
OBJ := $(SRC:src/%.cpp=build/%.o)
LDFLAGS += -lz

# Invalidate generated terrain and minimaps when world generation changes.
WORLD_INPUTS := $(sort $(wildcard src/world*.cpp src/*.h) src/mesh.cpp Makefile)
WORLD_KEY := $(shell cat $(WORLD_INPUTS) | cksum | awk '{print $$1}')
build/world_cache.o: $(WORLD_INPUTS)
build/world_cache.o: override CXXFLAGS += -DSKATE_WORLD_KEY=$(WORLD_KEY)u

sfskate: $(OBJ)
	$(CXX) -o $@ $^ $(LDFLAGS)

build/%.o: src/%.cpp $(wildcard src/*.h) | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build:
	mkdir -p build

run: sfskate
	./sfskate

clean:
	rm -rf build sfskate

.PHONY: run clean

# Measure actual throughput while replaying the same motion on every run.
# These flags apply only to this target. Normal play retains the 60 FPS cap.
.PHONY: benchmark
benchmark: sfskate
	@set -e; export SFSKATE_AUTOTEST=1 SFSKATE_FIXED_STEP=1 SFSKATE_NO_CAPTURE=1 SFSKATE_UNCAP=1; \
	measure_scene() { \
	    echo "$$1"; shift; \
	    log=$$(env "$$@" ./sfskate 2>&1) || { echo "$$log"; exit 1; }; \
	    printf '%s\n' "$$log" | grep 'SFSKATE: gameplay'; \
	}; \
	measure_scene 'Daytime skating' SFSKATE_PUSH=1 SFSKATE_SHOTS=6; \
	measure_scene 'Rainy night skating' SFSKATE_PUSH=1 SFSKATE_SHOTS=3 SFSKATE_TOD=2 SFSKATE_RAIN=1; \
	measure_scene 'Jet ski' SFSKATE_SKIRIDE=1; \
	measure_scene 'Foggy sunset flight' SFSKATE_FLY=4 SFSKATE_FOG=1 SFSKATE_TOD=1

# headless gameplay checks
SIM_TEST_SRC := $(wildcard tests/sim*.cpp)
SIM_TEST_OBJ := $(SIM_TEST_SRC:tests/%.cpp=build/tests/%.o)
SIM_ENG_SRC  := src/tag_mode.cpp src/world_terrain.cpp src/world_terrain_mesh.cpp src/world_collision.cpp src/world_bake.cpp src/world_gpu.cpp src/world_stream.cpp src/world_roads.cpp src/world_city.cpp src/world_buildings.cpp src/world_lombard.cpp src/world_shops.cpp src/world_interiors.cpp src/world_landmarks.cpp src/world_bridges.cpp src/world_spots.cpp src/world_towers.cpp src/world_transit.cpp src/world_peninsula.cpp src/gondola.cpp src/mesh.cpp src/models.cpp src/instance.cpp src/static_props.cpp src/prop_prefabs.cpp src/player.cpp src/player_draw.cpp src/traffic.cpp src/traffic_init.cpp src/traffic_interact.cpp src/jetski.cpp src/seaplane.cpp src/birds.cpp
SIM_ENG_OBJ  := $(SIM_ENG_SRC:src/%.cpp=build/%.o) build/world_cache.o

build/tests:
	mkdir -p build/tests

build/tests/%.o: tests/%.cpp $(wildcard src/*.h) $(wildcard tests/*.h) | build/tests
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/sim: $(SIM_TEST_OBJ) $(SIM_ENG_OBJ) | build
	$(CXX) -o $@ $^ $(LDFLAGS)

test: build/sim
	./build/sim

.PHONY: test

ifeq ($(UNAME_S),Darwin)
.PHONY: test-shaders
test-shaders: build/shaders
	./build/shaders

build/shaders: tests/shaders.cpp $(wildcard src/*.h) | build
	$(CXX) $(CXXFLAGS) $< -o $@ -framework OpenGL
endif
