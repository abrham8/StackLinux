CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -pthread -Wall -Wno-unused-function -Wno-unused-variable -Wno-sign-compare -Wno-format-truncation
OUT = ../build/stacklinuxd

all: $(OUT)

# nlohmann/json single header is not vendored in git; fetch the pinned release once.
# The raw CDN sometimes answers 503 (seen on CI runners), so retry with backoff and
# fall back to the jsDelivr mirror of the same tag before giving up.
JSON_VERSION = v3.11.3
JSON_URL = https://raw.githubusercontent.com/nlohmann/json/$(JSON_VERSION)/single_include/nlohmann/json.hpp
JSON_URL_FALLBACK = https://cdn.jsdelivr.net/gh/nlohmann/json@$(JSON_VERSION)/single_include/nlohmann/json.hpp
CURL_FETCH = curl -fSL --retry 3 --retry-all-errors --retry-delay 3 --connect-timeout 20

third_party/json.hpp:
	mkdir -p third_party
	@$(CURL_FETCH) -o third_party/json.hpp $(JSON_URL) || \
	  $(CURL_FETCH) -o third_party/json.hpp $(JSON_URL_FALLBACK) || \
	  { echo "could not download nlohmann/json $(JSON_VERSION)" >&2; rm -f third_party/json.hpp; exit 1; }
	@if ! grep -q "nlohmann" third_party/json.hpp; then \
	  echo "third_party/json.hpp is not the nlohmann/json header" >&2; \
	  rm -f third_party/json.hpp; exit 1; fi

$(OUT): src/main.cpp src/*.hpp third_party/json.hpp
	mkdir -p ../build
	$(CXX) $(CXXFLAGS) -o $(OUT) src/main.cpp -Ithird_party

clean:
	rm -f $(OUT)

.PHONY: all clean
