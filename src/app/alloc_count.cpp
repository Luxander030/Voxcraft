// Heap allocation counter for the debug overlay (CLAUDE.md §21 "memory allocation rates").
// Replaces the global operator new/delete of the game executable with thin malloc/free wrappers
// that bump one relaxed atomic counter: a few nanoseconds per allocation, nothing per free.
#include <atomic>
#include <cstdlib>
#include <new>

static std::atomic<unsigned long long> g_allocs{0};
unsigned long long vxAllocationCount() { return g_allocs.load(std::memory_order_relaxed); }

static void* vxAlloc(std::size_t n) {
    g_allocs.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new(std::size_t n) { return vxAlloc(n); }
void* operator new[](std::size_t n) { return vxAlloc(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
