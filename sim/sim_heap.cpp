// sim_heap.cpp — the watch's DRAM and PSRAM as two TLSF heaps (see sim_heap.h).
//
// Allocation calls linked into the simulator go through the same TLSF heaps on each host.
// Blocks are released by address, even outside the firmware scope.
//
// With SIM_NATIVE_RUNTIME, allocations use the host heap. The firmware's heap queries
// use the board's default values to keep its resource checks available.

#include "sim_heap.h"

#include "esp_heap_caps.h"  // sim/shim: the caps bits and the functions defined below
#include "tlsf.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#ifdef __APPLE__
// Mach-O needs definitions for TLSF's optional ESP-IDF heap poisoning hooks.
extern "C" void block_absorb_post_hook(void*, size_t, bool) {}
extern "C" bool tlsf_check_hook(void*, size_t, bool) { return true; }
#endif

#ifndef SIM_NATIVE_RUNTIME
extern "C" {
void* __real_malloc(size_t);
void __real_free(void*);
void* __real_calloc(size_t, size_t);
void* __real_realloc(void*, size_t);
}
#endif

// The firmware's loop task (main.cpp; sim_stack.cpp has Arduino's 8 KB). Weak: the heap's own
// tests link no firmware
__attribute__((weak)) size_t getArduinoLoopTaskStackSize();

namespace {

using SimHeap::DRAM;
using SimHeap::PSRAM;

struct Heap {
    uint8_t* base = nullptr;
    size_t size = 0;
    tlsf_t tlsf = nullptr;
    size_t total = 0, free = 0, min_free = 0, blocks = 0, failed = 0;

    bool owns(const void* p) const {
        return base && static_cast<const uint8_t*>(p) >= base && static_cast<const uint8_t*>(p) < base + size;
    }
};

Heap g_heap[2];
size_t g_size[2] = {SimHeap::kDefaultDram, SimHeap::kDefaultPsram};
bool g_ready = false;
esp_alloc_failed_hook_t g_failed_hook = nullptr;  // the firmware's, as ESP-IDF calls it
std::atomic_flag g_lock = ATOMIC_FLAG_INIT;
int g_firmware = 0;  // modified only by the simulator thread
std::atomic<std::thread::id> g_firmware_thread{};

#ifndef SIM_NATIVE_RUNTIME
bool inFirmware() {
    // Checking a thread-local variable can allocate on MinGW, recursing into malloc.
    const auto owner = g_firmware_thread.load();
    return owner != std::thread::id{} && owner == std::this_thread::get_id();
}
#endif

void setActive(bool active) {
    g_firmware_thread.store(active ? std::this_thread::get_id() : std::thread::id{});
}

struct Lock {
    Lock() {
        while (g_lock.test_and_set(std::memory_order_acquire)) {
        }
    }
    ~Lock() { g_lock.clear(std::memory_order_release); }
};

void ready() {  // under the lock
    if (g_ready) return;
    for (int r = 0; r < 2; ++r) {
        Heap& h = g_heap[r];
        h.size = g_size[r];
#ifdef SIM_NATIVE_RUNTIME
        h.base = static_cast<uint8_t*>(std::malloc(h.size));
#else
        h.base = static_cast<uint8_t*>(__real_malloc(h.size));
#endif
        h.tlsf = h.base ? tlsf_create_with_pool(h.base, h.size, h.size) : nullptr;
        if (!h.tlsf) {
            std::fprintf(stderr, "[heap] cannot create the %s heap (%zu bytes)\n", r == DRAM ? "DRAM" : "PSRAM",
                         h.size);
            std::abort();
        }
        h.total = h.size - tlsf_size(h.tlsf) - tlsf_pool_overhead();
        h.free = h.min_free = h.total;
    }
    g_ready = true;
}

Heap* owner(const void* p) {
    if (!g_ready || !p) return nullptr;  // the heaps never move once made
    for (Heap& h : g_heap) {
        if (h.owns(p)) return &h;
    }
    return nullptr;
}

size_t cost(void* p) { return tlsf_block_size(p) + tlsf_alloc_overhead(); }

void* take(Heap& h, size_t n) {
    void* p = tlsf_malloc(h.tlsf, n);
    if (!p) return nullptr;
    h.free -= cost(p);
    if (h.free < h.min_free) h.min_free = h.free;
    ++h.blocks;
    return p;
}

void give(Heap& h, void* p) {
    h.free += cost(p);
    --h.blocks;
    tlsf_free(h.tlsf, p);
}

// Heaps an allocation may use, best first
int order(size_t n, uint32_t caps, bool plain, int out[2]) {
    if (plain) {  // malloc/new on Arduino-ESP32 with PSRAM
        out[0] = n <= SimHeap::kAlwaysInternal ? DRAM : PSRAM;
        out[1] = out[0] == DRAM ? PSRAM : DRAM;
        return 2;
    }
    if (caps & MALLOC_CAP_SPIRAM) {
        out[0] = PSRAM;
        return 1;
    }
    if (caps & MALLOC_CAP_INTERNAL) {
        out[0] = DRAM;
        return 1;
    }
    out[0] = DRAM;  // 8BIT / DEFAULT: any byte-addressable memory, internal first
    out[1] = PSRAM;
    return 2;
}

#ifdef SIM_NATIVE_RUNTIME
void* allocate(size_t n, uint32_t, bool) { return n ? std::malloc(n) : nullptr; }

void release(void* p) { std::free(p); }

void* reallocate(void* p, size_t n, uint32_t, bool) {
    if (!p) return n ? std::malloc(n) : nullptr;
    if (n == 0) {
        std::free(p);
        return nullptr;
    }
    return std::realloc(p, n);
}
#else
void* allocate(size_t n, uint32_t caps, bool plain) {
    if (n == 0) return nullptr;  // heap_caps_malloc(0) is NULL on the chip too
    Lock lock;
    ready();
    int heaps[2];
    const int k = order(n, caps, plain, heaps);
    for (int i = 0; i < k; ++i) {
        if (void* p = take(g_heap[heaps[i]], n)) return p;
    }
    ++g_heap[heaps[0]].failed;
    if (g_failed_hook)
        g_failed_hook(n, plain ? MALLOC_CAP_DEFAULT : caps, plain ? "malloc" : "heap_caps_malloc");
    return nullptr;
}

void release(void* p) {
    if (!p) return;
    if (Heap* h = owner(p)) {
        Lock lock;
        give(*h, p);
        return;
    }
    __real_free(p);
}

void* reallocate(void* p, size_t n, uint32_t caps, bool plain) {
    if (!p) return allocate(n, caps, plain);
    if (n == 0) {
        release(p);
        return nullptr;
    }
    Heap* h = owner(p);
    if (!h) return __real_realloc(p, n);  // a host block stays on the host
    int heaps[2];
    const int k = order(n, caps, plain, heaps);
    size_t old_size;
    {
        Lock lock;
        old_size = tlsf_block_size(p);
        for (int i = 0; i < k; ++i) {
            if (&g_heap[heaps[i]] != h) continue;
            const size_t before = cost(p);  // grow or shrink where it is, if allowed and it fits
            if (void* q = tlsf_realloc(h->tlsf, p, n)) {
                h->free = h->free + before - cost(q);
                if (h->free < h->min_free) h->min_free = h->free;
                return q;
            }
        }
    }
    void* q = allocate(n, caps, plain);  // elsewhere: copy, then let the old block go
    if (!q) return nullptr;              // the old block stays valid, as realloc promises
    std::memcpy(q, p, old_size < n ? old_size : n);
    release(p);
    return q;
}
#endif

Heap& byCaps(uint32_t caps) { return g_heap[(caps & MALLOC_CAP_SPIRAM) ? PSRAM : DRAM]; }

size_t largest(Heap& h) {
    size_t best = 0;
    tlsf_walk_pool(
        tlsf_get_pool(h.tlsf),
        [](void*, size_t size, int used, void* user) -> bool {
            size_t* b = static_cast<size_t*>(user);
            if (!used && size > *b) *b = size;
            return true;
        },
        &best);
    return best;
}

// The sizes, set before the firmware's static constructors allocate: the first allocation makes
// the heaps. The loop task's stack beyond the first 8 KB comes out of DRAM.
#ifndef SIM_NATIVE_RUNTIME
void sizesFromArgs(int argc, char** argv) {
    const size_t loop = getArduinoLoopTaskStackSize ? getArduinoLoopTaskStackSize() : SimHeap::kCalibratedLoopStack;
    if (loop > SimHeap::kCalibratedLoopStack)
        g_size[SimHeap::DRAM] -= loop - SimHeap::kCalibratedLoopStack;
    for (int i = 1; i + 1 < argc; ++i) {
        const size_t kb = std::strtoul(argv[i + 1], nullptr, 10);
        if (std::strcmp(argv[i], "--dram-kb") == 0 && kb)
            g_size[SimHeap::DRAM] = kb * 1024;
        else if (std::strcmp(argv[i], "--psram-kb") == 0 && kb)
            g_size[SimHeap::PSRAM] = kb * 1024;
    }
}

#ifdef _WIN32
__attribute__((constructor(101))) void readHeapOptions() {
    sizesFromArgs(__argc, __argv);
}
#else
__attribute__((constructor(101))) void readHeapOptions(int argc, char** argv, char**) {
    sizesFromArgs(argc, argv);
}
#endif
#endif

}  // namespace

namespace SimHeap {

void configure(size_t dram_bytes, size_t psram_bytes) {
    Lock lock;
    if (g_ready) return;
    if (dram_bytes) g_size[DRAM] = dram_bytes;
    if (psram_bytes) g_size[PSRAM] = psram_bytes;
}

Stats stats(Region r) {
    Lock lock;
    ready();
    Heap& h = g_heap[r];
    Stats s;
    s.total = h.total;
    s.free = h.free;
    s.min_free = h.min_free;
    s.largest_free = largest(h);
    s.blocks = h.blocks;
    s.failed = h.failed;
    return s;
}

std::string json() {
    std::string out = "{";
    const char* names[2] = {"dram", "psram"};
    for (int r = 0; r < 2; ++r) {
        const Stats s = stats(static_cast<Region>(r));
        char buf[256];
        std::snprintf(buf, sizeof buf,
                      "%s\"%s\": {\"total\": %zu, \"free\": %zu, \"min_free\": %zu, \"largest\": %zu, "
                      "\"blocks\": %zu, \"failed\": %zu}",
                      r ? ", " : "", names[r], s.total, s.free, s.min_free, s.largest_free, s.blocks, s.failed);
        out += buf;
    }
    out += "}";
    return out;
}

void* capsMalloc(size_t n, uint32_t caps) { return allocate(n, caps, false); }

void* capsCalloc(size_t count, size_t n, uint32_t caps) {
    size_t total;
    if (__builtin_mul_overflow(count, n, &total)) return nullptr;
    void* p = allocate(total, caps, false);
    if (p) std::memset(p, 0, total);
    return p;
}

void* capsRealloc(void* p, size_t n, uint32_t caps) { return reallocate(p, n, caps, false); }
void capsFree(void* p) { release(p); }

size_t freeSize(uint32_t caps) {
    Lock lock;
    ready();
    return byCaps(caps).free;
}

size_t totalSize(uint32_t caps) {
    Lock lock;
    ready();
    return byCaps(caps).total;
}

size_t minFreeSize(uint32_t caps) {
    Lock lock;
    ready();
    return byCaps(caps).min_free;
}

size_t largestFreeBlock(uint32_t caps) {
    Lock lock;
    ready();
    return largest(byCaps(caps));
}

void info(uint32_t caps, multi_heap_info_t* out) {
    Lock lock;
    ready();
    Heap& h = byCaps(caps);
    *out = multi_heap_info_t{};
    out->total_free_bytes = h.free;
    out->total_allocated_bytes = h.total - h.free;
    out->largest_free_block = largest(h);
    out->minimum_free_bytes = h.min_free;
    out->allocated_blocks = h.blocks;
}

Firmware::Firmware() {
    if (++g_firmware == 1)
        setActive(true);
}

Firmware::~Firmware() {
    if (--g_firmware == 0)
        setActive(false);
}

Host::Host() : saved_(g_firmware) {
    g_firmware = 0;
    setActive(false);
}

Host::~Host() {
    g_firmware = saved_;
    setActive(g_firmware > 0);
}

}  // namespace SimHeap

// ============ The firmware's API (sim/shim/esp_heap_caps.h) ============

extern "C" {

void* heap_caps_malloc(size_t size, uint32_t caps) { return SimHeap::capsMalloc(size, caps); }
void* heap_caps_calloc(size_t n, size_t size, uint32_t caps) { return SimHeap::capsCalloc(n, size, caps); }
void* heap_caps_realloc(void* ptr, size_t size, uint32_t caps) { return SimHeap::capsRealloc(ptr, size, caps); }
void heap_caps_free(void* ptr) { SimHeap::capsFree(ptr); }
size_t heap_caps_get_free_size(uint32_t caps) { return SimHeap::freeSize(caps); }
size_t heap_caps_get_total_size(uint32_t caps) { return SimHeap::totalSize(caps); }
size_t heap_caps_get_minimum_free_size(uint32_t caps) { return SimHeap::minFreeSize(caps); }
size_t heap_caps_get_largest_free_block(uint32_t caps) { return SimHeap::largestFreeBlock(caps); }
void heap_caps_get_info(multi_heap_info_t* info, uint32_t caps) { SimHeap::info(caps, info); }
int heap_caps_register_failed_alloc_callback(esp_alloc_failed_hook_t callback) {
    g_failed_hook = callback;
    return 0;
}
void* ps_malloc(size_t size) { return SimHeap::capsMalloc(size, MALLOC_CAP_SPIRAM); }
void* ps_calloc(size_t n, size_t size) { return SimHeap::capsCalloc(n, size, MALLOC_CAP_SPIRAM); }
void* ps_realloc(void* ptr, size_t size) { return SimHeap::capsRealloc(ptr, size, MALLOC_CAP_SPIRAM); }

// ============ Allocation calls wrapped by the linker ============
#ifndef SIM_NATIVE_RUNTIME

void* __wrap_malloc(size_t n) { return inFirmware() ? allocate(n, 0, true) : __real_malloc(n); }

void __wrap_free(void* p) { release(p); }

void* __wrap_calloc(size_t count, size_t n) {
    if (!inFirmware()) return __real_calloc(count, n);
    size_t total;
    if (__builtin_mul_overflow(count, n, &total)) return nullptr;
    void* p = allocate(total, 0, true);
    if (p) std::memset(p, 0, total);
    return p;
}

void* __wrap_realloc(void* p, size_t n) {
    if (!p) return __wrap_malloc(n);
    return reallocate(p, n, 0, true);
}
#endif  // SIM_NATIVE_RUNTIME

}  // extern "C"
