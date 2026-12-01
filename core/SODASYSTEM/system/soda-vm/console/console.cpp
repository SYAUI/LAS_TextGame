/* console.cpp - SODA-VM console frontend */
#include "vm.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <iostream>
#include <atomic>
#ifndef _WIN32
#include <thread>
#include <chrono>
#endif
#include <csignal>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

typedef soda_vm_t* (*create_fn)(uint32_t);
typedef void (*destroy_fn)(soda_vm_t*);
typedef int (*load_fn)(soda_vm_t*, const void*, size_t);
typedef int (*set_disk_fn)(soda_vm_t*, const void*, size_t);
typedef int (*run_fn)(soda_vm_t*, int);
typedef int (*feed_fn)(soda_vm_t*, const char*);
typedef int (*read_fn)(soda_vm_t*, char*, int);
typedef int (*done_fn)(const soda_vm_t*);
typedef int (*waiting_fn)(const soda_vm_t*);
typedef void (*stop_fn)(soda_vm_t*);
typedef const char* (*error_fn)(const soda_vm_t*);

struct Api {
    create_fn create;
    destroy_fn destroy;
    load_fn load;
    set_disk_fn set_disk;
    run_fn run;
    feed_fn feed;
    read_fn read;
    done_fn done;
    waiting_fn waiting;
    stop_fn stop;
    error_fn error;
    void* lib;
};

static std::atomic<bool> stop_flag(false);
static std::atomic<bool> input_closed(false);
static void on_signal(int) { stop_flag = true; }

#ifdef _WIN32
static Api* g_api = nullptr;
static soda_vm_t* g_vm = nullptr;
static DWORD WINAPI input_thread(LPVOID) {
    std::string line;
    while (!stop_flag && std::getline(std::cin, line)) g_api->feed(g_vm, line.c_str());
    input_closed = true;
    return 0;
}
#endif

static bool load_api(Api& api) {
    memset(&api, 0, sizeof(api));
#ifdef _WIN32
    HMODULE lib = LoadLibraryA("soda_vm.dll");
    if (!lib) {
        std::fprintf(stderr, "soda-vm: cannot load soda_vm.dll (error %lu)\n",
                     (unsigned long)GetLastError());
        return false;
    }
    api.lib = (void*)lib;
    api.create = (create_fn)GetProcAddress(lib, "soda_vm_create");
    api.destroy = (destroy_fn)GetProcAddress(lib, "soda_vm_destroy");
    api.load = (load_fn)GetProcAddress(lib, "soda_vm_load");
    api.set_disk = (set_disk_fn)GetProcAddress(lib, "soda_vm_set_disk");
    api.run = (run_fn)GetProcAddress(lib, "soda_vm_run");
    api.feed = (feed_fn)GetProcAddress(lib, "soda_vm_feed_line");
    api.read = (read_fn)GetProcAddress(lib, "soda_vm_read_output");
    api.done = (done_fn)GetProcAddress(lib, "soda_vm_done");
    api.waiting = (waiting_fn)GetProcAddress(lib, "soda_vm_waiting");
    api.stop = (stop_fn)GetProcAddress(lib, "soda_vm_stop");
    api.error = (error_fn)GetProcAddress(lib, "soda_vm_error");
#else
    const char* paths[] = { "./libsoda_vm.so", "libsoda_vm.so", nullptr };
    void* lib = nullptr;
    for (int i = 0; paths[i] && !lib; i++) lib = dlopen(paths[i], RTLD_NOW);
    if (!lib) {
        std::fprintf(stderr, "soda-vm: cannot load libsoda_vm.so: %s\n", dlerror());
        return false;
    }
    api.lib = lib;
    api.create = (create_fn)dlsym(lib, "soda_vm_create");
    api.destroy = (destroy_fn)dlsym(lib, "soda_vm_destroy");
    api.load = (load_fn)dlsym(lib, "soda_vm_load");
    api.set_disk = (set_disk_fn)dlsym(lib, "soda_vm_set_disk");
    api.run = (run_fn)dlsym(lib, "soda_vm_run");
    api.feed = (feed_fn)dlsym(lib, "soda_vm_feed_line");
    api.read = (read_fn)dlsym(lib, "soda_vm_read_output");
    api.done = (done_fn)dlsym(lib, "soda_vm_done");
    api.waiting = (waiting_fn)dlsym(lib, "soda_vm_waiting");
    api.stop = (stop_fn)dlsym(lib, "soda_vm_stop");
    api.error = (error_fn)dlsym(lib, "soda_vm_error");
#endif
    if (!api.create || !api.destroy || !api.load || !api.set_disk || !api.run || !api.feed ||
        !api.read || !api.done || !api.waiting || !api.stop || !api.error) {
        std::fprintf(stderr, "soda-vm: core is missing exported API\n");
        return false;
    }
    return true;
}

static bool read_file(const char* path, std::vector<unsigned char>& data) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n < 0) { std::fclose(f); return false; }
    data.resize((size_t)n);
    size_t got = data.empty() ? 0 : std::fread(data.data(), 1, data.size(), f);
    std::fclose(f);
    return got == data.size();
}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::fprintf(stderr, "usage: soda-vm <boot.img> [data.img]\n");
        return 2;
    }
    std::vector<unsigned char> image;
    if (!read_file(argv[1], image)) {
        std::fprintf(stderr, "soda-vm: cannot read %s\n", argv[1]);
        return 2;
    }
    Api api;
    if (!load_api(api)) return 3;
    soda_vm_t* vm = api.create(64);
    if (!vm) { std::fprintf(stderr, "soda-vm: create failed\n"); return 4; }
    if (argc == 3) {
        std::vector<unsigned char> disk;
        if (!read_file(argv[2], disk)) {
            std::fprintf(stderr, "soda-vm: cannot read %s\n", argv[2]);
            api.destroy(vm);
            return 2;
        }
        api.set_disk(vm, disk.data(), disk.size());
    }
    int r = api.load(vm, image.data(), image.size());
    if (r != 0) {
        std::fprintf(stderr, "soda-vm: load failed (%d): %s\n", r, api.error(vm));
        api.destroy(vm);
        return 5;
    }
    std::signal(SIGINT, on_signal);
#ifdef SIGTERM
    std::signal(SIGTERM, on_signal);
#endif

#ifdef _WIN32
    g_api = &api;
    g_vm = vm;
    HANDLE reader_handle = CreateThread(nullptr, 0, input_thread, nullptr, 0, nullptr);
    if (reader_handle) CloseHandle(reader_handle);
#else
    std::thread reader([&]() {
        std::string line;
        while (!stop_flag && std::getline(std::cin, line)) {
            api.feed(vm, line.c_str());
        }
        input_closed = true;
    });
    reader.detach();
#endif

    char buf[1024];
    bool running = true;
    while (running && !stop_flag) {
        int rr = api.run(vm, 200000);
        for (;;) {
            int n = api.read(vm, buf, sizeof(buf));
            if (n <= 0) break;
            std::fwrite(buf, 1, (size_t)n, stdout);
            std::fflush(stdout);
        }
        if (rr == 0 || api.done(vm)) break;
        if (input_closed && api.waiting(vm)) break;
#ifdef _WIN32
        Sleep(1);
#else
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
#endif
    }
    for (;;) {
        int n = api.read(vm, buf, sizeof(buf));
        if (n <= 0) break;
        std::fwrite(buf, 1, (size_t)n, stdout);
        std::fflush(stdout);
    }
    const char* err = api.error(vm);
    if (err && *err) std::fprintf(stderr, "\nsoda-vm: %s\n", err);
    api.destroy(vm);
    std::fprintf(stdout, "\n");
    return 0;
}
