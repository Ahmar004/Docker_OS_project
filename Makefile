CXX      = g++
CXXFLAGS = -Wall -Wextra -std=c++17 -pthread
LIBS     = -lncurses -lrt

.PHONY: all clean

all: arbiter_bin hip_bin asp_bin
	@echo "Build complete."

arbiter_bin: arbiter/arbiter.cpp arbiter/shared.h arbiter/inventory.h
	$(CXX) $(CXXFLAGS) arbiter/arbiter.cpp -o arbiter_bin $(LIBS)

hip_bin: hip/hip.cpp hip/shared.h
	$(CXX) $(CXXFLAGS) hip/hip.cpp -o hip_bin $(LIBS)

asp_bin: asp/asp.cpp asp/shared.h
	$(CXX) $(CXXFLAGS) asp/asp.cpp -o asp_bin $(LIBS)

clean:
	rm -f arbiter_bin hip_bin asp_bin