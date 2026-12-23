CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -pthread -Wall -Wno-unused-function -Wno-unused-variable -Wno-sign-compare -Wno-format-truncation
OUT = ../build/stacklinuxd

all: $(OUT)

# nlohmann/json single header is not vendored in git; fetch the pinned release once.
third_party/json.hpp:
	mkdir -p third_party
	curl -fSL -o third_party/json.hpp https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp

$(OUT): src/main.cpp src/*.hpp third_party/json.hpp
	mkdir -p ../build
	$(CXX) $(CXXFLAGS) -o $(OUT) src/main.cpp -Ithird_party

clean:
	rm -f $(OUT)

.PHONY: all clean
