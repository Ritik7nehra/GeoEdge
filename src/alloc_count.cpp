// Counts every heap allocation in the program, so "no allocation per frame" is
// something the tests check instead of something we claim.
#include <atomic>
#include <cstdlib>
#include <new>

#include "geoedge/alloc_count.hpp"

namespace {
std::atomic<unsigned long long> g_count{0};
void* counted(std::size_t n) {
    g_count.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
}  // namespace

namespace geoedge {
unsigned long long allocation_count() { return g_count.load(std::memory_order_relaxed); }
}  // namespace geoedge

void* operator new(std::size_t n) { return counted(n); }
void* operator new[](std::size_t n) { return counted(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
