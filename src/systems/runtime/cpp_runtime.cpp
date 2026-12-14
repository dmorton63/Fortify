#include <stddef.h>
#include <stdint.h>

#include "fortify/systems/runtime/cpp_runtime.h"

namespace {
constexpr size_t kEarlyHeapSize = 1024 * 1024;
alignas(16) uint8_t g_early_heap[kEarlyHeapSize];
size_t g_early_heap_used = 0;

void *early_alloc(size_t size, size_t alignment) {
    if (alignment == 0) {
        alignment = 1;
    }

    uintptr_t base = reinterpret_cast<uintptr_t>(g_early_heap);
    uintptr_t current = base + g_early_heap_used;
    uintptr_t aligned = (current + (alignment - 1)) & ~(static_cast<uintptr_t>(alignment - 1));
    size_t next_used = static_cast<size_t>(aligned - base) + size;

    if (next_used > kEarlyHeapSize) {
        return nullptr;
    }

    g_early_heap_used = next_used;
    return reinterpret_cast<void *>(aligned);
}
}

void *operator new(size_t size) {
    if (size == 0) {
        size = 1;
    }
    return early_alloc(size, alignof(max_align_t));
}

void *operator new[](size_t size) {
    if (size == 0) {
        size = 1;
    }
    return early_alloc(size, alignof(max_align_t));
}

void operator delete(void *ptr) noexcept {
    (void)ptr;
}

void operator delete[](void *ptr) noexcept {
    (void)ptr;
}

void operator delete(void *ptr, size_t size) noexcept {
    (void)ptr;
    (void)size;
}

void operator delete[](void *ptr, size_t size) noexcept {
    (void)ptr;
    (void)size;
}

extern "C" void __cxa_pure_virtual(void) {
    for (;;) {
        __asm__ volatile ("hlt");
    }
}

extern "C" void *memcpy(void *destination, const void *source, size_t size) {
    uint8_t *dst = static_cast<uint8_t *>(destination);
    const uint8_t *src = static_cast<const uint8_t *>(source);
    for (size_t i = 0; i < size; i++) dst[i] = src[i];
    return destination;
}

extern "C" void *memset(void *destination, int value, size_t size) {
    uint8_t *dst = static_cast<uint8_t *>(destination);
    for (size_t i = 0; i < size; i++) dst[i] = static_cast<uint8_t>(value);
    return destination;
}

extern "C" void *memmove(void *destination, const void *source, size_t size) {
    uint8_t *dst = static_cast<uint8_t *>(destination);
    const uint8_t *src = static_cast<const uint8_t *>(source);
    if (dst < src) {
        for (size_t i = 0; i < size; i++) dst[i] = src[i];
    } else if (dst > src) {
        for (size_t i = size; i > 0; i--) dst[i - 1] = src[i - 1];
    }
    return destination;
}

extern "C" void (*__init_array_start[])(void);
extern "C" void (*__init_array_end[])(void);

void cpp_runtime_init(void) {
    for (size_t i = 0; &__init_array_start[i] < __init_array_end; i++) {
        __init_array_start[i]();
    }
}
