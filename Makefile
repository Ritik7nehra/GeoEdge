CXX      ?= c++
CXXFLAGS ?= -O2
FLAGS    := -pthread -std=c++17 -Wall -Wextra -Wpedantic -Wshadow -Iinclude $(CXXFLAGS)
HDRS     := $(wildcard include/geoedge/*.hpp)
APP_SRC  := src/main.cpp src/experiments.cpp src/bench.cpp src/server.cpp src/aero_experiments.cpp src/dataset.cpp src/nn_cmd.cpp src/loadkf_cmd.cpp src/fatigue_cmd.cpp src/pipeline_cmd.cpp src/emit_cmd.cpp src/alloc_count.cpp

all: build/geoedge build/tests

build/geoedge: $(APP_SRC) $(HDRS) | build
	$(CXX) $(FLAGS) -DGEOEDGE_FLAGS='"$(CXXFLAGS)"' $(APP_SRC) -o $@

# Optimised build for measuring: -O3 and, if ARCH is given, the native instruction set
#   make fast                      (-O3)
#   make fast ARCH="-march=native" (x86; on Apple silicon use ARCH="-mcpu=native")
# Binary: build/geoedge_fast. Not portable when ARCH is set. Same tests are run against it by `make fast-test`.
ARCH ?=
build/geoedge_fast: $(APP_SRC) $(HDRS) | build
	$(CXX) -pthread -std=c++17 -Wall -Wextra -Wpedantic -Wshadow -Iinclude -O3 $(ARCH) -DGEOEDGE_FLAGS='"-O3 $(ARCH)"' $(APP_SRC) -o $@

fast: build/geoedge_fast

fast-bench: build/geoedge_fast
	./build/geoedge_fast bench

build/tests: tests/test_main.cpp src/alloc_count.cpp $(HDRS) | build
	$(CXX) $(FLAGS) tests/test_main.cpp src/alloc_count.cpp -o $@

build:
	mkdir -p build results

test: build/tests
	./build/tests

serve: build/geoedge
	./build/geoedge serve

results: build/geoedge
	mkdir -p results
	./build/geoedge compare
	./build/geoedge sweep
	./build/geoedge bench
	./build/geoedge aero
	./build/geoedge loadkf
	./build/geoedge pipeline 20 models/arm_curv.gemodel

# Memory and undefined-behaviour checks.
sanitize: | build
	$(CXX) $(FLAGS) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover tests/test_main.cpp src/alloc_count.cpp -o build/tests_san
	./build/tests_san

# Cloud layer (see docs/CLOUD.md)
cloud-test: build/geoedge
	python3 -m unittest discover -s cloud/tests

fleet-demo: build/geoedge
	python3 cloud/fleet/fleet.py --devices 20 --damaged 0.25 --messages 30 --sink dir:build/lake --truth build/fleet_truth.json

clean:
	rm -rf build

.PHONY: all test serve results sanitize clean fast fast-bench cloud-test fleet-demo
