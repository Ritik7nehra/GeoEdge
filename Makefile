CXX      ?= c++
CXXFLAGS ?= -O2
FLAGS    := -std=c++17 -Wall -Wextra -Wpedantic -Wshadow -Iinclude $(CXXFLAGS)
HDRS     := $(wildcard include/geoedge/*.hpp)
APP_SRC  := src/main.cpp src/experiments.cpp src/bench.cpp src/server.cpp src/alloc_count.cpp

all: build/geoedge build/tests

build/geoedge: $(APP_SRC) $(HDRS) | build
	$(CXX) $(FLAGS) -DGEOEDGE_FLAGS='"$(CXXFLAGS)"' $(APP_SRC) -o $@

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

# Memory and undefined-behaviour checks.
sanitize: | build
	$(CXX) $(FLAGS) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover tests/test_main.cpp src/alloc_count.cpp -o build/tests_san
	./build/tests_san

clean:
	rm -rf build

.PHONY: all test serve results sanitize clean
