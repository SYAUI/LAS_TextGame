# SODA-VM Linux build
CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Icore
LDFLAGS ?=
BUILD ?= ../out/soda-vm

CORE_SRC := core/vm_core.cpp
CONSOLE_SRC := console/console.cpp

.PHONY: all clean test image windows

all: $(BUILD)/libsoda_vm.so $(BUILD)/soda-vm $(BUILD)/guest.bin

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/libsoda_vm.so: $(CORE_SRC) core/vm.h ../src/include/soda-pv.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -shared $< -o $@

$(BUILD)/soda-vm: $(CONSOLE_SRC) core/vm.h | $(BUILD)
	$(CXX) $(CXXFLAGS) $< -o $@ -ldl -pthread

$(BUILD)/guest.bin: tests/guest.asm | $(BUILD)
	nasm -f bin $< -o $@

test: all
	cd $(BUILD) && printf 'hello\n' | ./soda-vm ./guest.bin

image:
	python3 ../tools/mkvmimg.py ../out/kernel.elf ../out/soda-vm.img

windows: | $(BUILD)
	x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -Wno-cast-function-type -Icore -shared $(CORE_SRC) -o $(BUILD)/soda_vm.dll -static-libgcc -static-libstdc++
	x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -Wno-cast-function-type -Icore $(CONSOLE_SRC) -o $(BUILD)/soda-vm.exe -static-libgcc -static-libstdc++

clean:
	rm -rf $(BUILD)
