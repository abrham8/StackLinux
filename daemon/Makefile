CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -pthread -Wall -Wno-unused-function -Wno-unused-variable -Wno-sign-compare -Wno-format-truncation
OUT = ../build/stacklinuxd

all: $(OUT)

$(OUT): src/main.cpp src/*.hpp third_party/json.hpp
	mkdir -p ../build
	$(CXX) $(CXXFLAGS) -o $(OUT) src/main.cpp -Ithird_party

clean:
	rm -f $(OUT)

.PHONY: all clean
