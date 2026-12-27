#pragma once
#include <cstdlib>
#include <new>

// Include in one translation unit per isolated test executable. A negative
// countdown disables injection, zero fails the next allocation only.
static int denyAfter=-1;
static size_t largestRequest{};
void* operator new(size_t size) {
    if (size>largestRequest) largestRequest=size;
    if (denyAfter>=0 && denyAfter--==0) throw std::bad_alloc{};
    if (auto p=std::malloc(size?size:1)) return p;
    throw std::bad_alloc{};
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p,size_t) noexcept { std::free(p); }
