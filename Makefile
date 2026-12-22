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
WORLD_INPUTS := $(sort $(wildcard src/world*.cpp) src/world.h src/world_internal.h src/world_city_internal.h src/world_gpu_internal.h src/world_cache.h src/common.h src/mesh.h src/mesh.cpp src/spatial.h src/instance.h src/models.h Makefile)
WORLD_KEY := $(shell cat $(WORLD_INPUTS) | cksum | awk '{print $$1}')
build/world_cache.o: $(WORLD_INPUTS)
build/world_cache.o: override CXXFLAGS += -DSKATE_WORLD_KEY=$(WORLD_KEY)u

sfskate: $(OBJ)
	$(CXX) -o $@ $^ $(LDFLAGS)

build/%.o: src/%.cpp | build
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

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
SIM_NON_ENG  := src/main.cpp src/audio.cpp src/autotest.cpp src/camera_rig.cpp src/fx.cpp src/hud.cpp src/signs.cpp src/weather.cpp $(wildcard src/render*.cpp)
SIM_ENG_SRC  := $(filter-out $(SIM_NON_ENG), $(SRC))
SIM_ENG_OBJ  := $(SIM_ENG_SRC:src/%.cpp=build/%.o)

build/tests:
	mkdir -p build/tests

build/tests/%.o: tests/%.cpp | build/tests
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

build/sim: $(SIM_TEST_OBJ) $(SIM_ENG_OBJ) | build
	$(CXX) -o $@ $^ $(LDFLAGS)

test: build/sim
	./build/sim

.PHONY: test

-include $(OBJ:.o=.d) $(SIM_TEST_OBJ:.o=.d)

ifeq ($(UNAME_S),Darwin)
.PHONY: test-shaders
test-shaders: build/shaders
	./build/shaders

build/shaders: tests/shaders.cpp $(wildcard src/*.h) | build
	$(CXX) $(CXXFLAGS) $< -o $@ -framework OpenGL
endif
