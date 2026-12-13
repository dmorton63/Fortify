#include "fortify/systems/memory/memory.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <string>

namespace {
constexpr uint64_t kVirt = 0xFFFF8000FEE00000ULL;
constexpr uint64_t kPhys = 0xFEE00000ULL;
constexpr uint64_t kMask = 0x000FFFFFFFFFF000ULL;
constexpr uint64_t kNx = 1ULL << 63U;
alignas(4096) uint64_t tables[16][512];
uint64_t next_frame;
uint64_t allocation_limit;
uint64_t invalidated;
uint64_t cr4;
std::string error;

void reset() {
    for (auto &table : tables) std::fill(table, table + 512, 0);
    next_frame = 1;
    allocation_limit = 16;
    invalidated = 0;
    cr4 = 0;
    error.clear();
}

uint64_t *child(uint64_t entry) {
    return tables[(entry & kMask) / 4096];
}

uint64_t *directory() {
    return child(child(tables[0][(kVirt >> 39U) & 511])[(kVirt >> 30U) & 511]);
}

uint64_t *leaves() {
    return child(directory()[(kVirt >> 21U) & 511]);
}

void check_mapping() {
    assert(leaves()[(kVirt >> 12U) & 511] == (kPhys | 0x1B));
    assert(invalidated == kVirt);
    assert(error.empty());
}
}

bool pmm_ready(void) { return true; }
bool vmm_ready(void) { return true; }
uint64_t vmm_hhdm_offset(void) { return reinterpret_cast<uint64_t>(tables); }
bool pmm_alloc_frame(uint64_t *out) {
    if (next_frame == allocation_limit) return false;
    *out = next_frame++ * 4096;
    return true;
}
void log_error(const char *text) { error = text; }
extern "C" uint64_t fortify_mmio_test_cr3(void) { return 0; }
extern "C" uint64_t fortify_mmio_test_cr4(void) { return cr4; }
extern "C" void fortify_mmio_test_invalidate(uint64_t virt) { invalidated = virt; }

int main() {
    reset();
    assert(vmm_map_page(kVirt, kPhys, 0x3));
    uint64_t translated = 0;
    assert(vmm_translate(kVirt + 123, &translated));
    assert(translated == kPhys + 123);
    assert(!vmm_translate(kVirt + 0x1000, &translated));
    assert(vmm_unmap_page(kVirt));
    assert(!vmm_translate(kVirt, &translated));
    assert(leaves()[(kVirt >> 12U) & 511] == 0);

    reset();
    assert(vmm_map_mmio_page(kVirt, kPhys));
    check_mapping();
    const uint64_t allocated = next_frame;
    assert(vmm_map_mmio_page(kVirt, kPhys));
    assert(next_frame == allocated);
    assert(!vmm_map_mmio_page(kVirt, kPhys + 4096));
    assert((leaves()[(kVirt >> 12U) & 511] & kMask) == kPhys);

    for (uint64_t huge_size : {0x200000ULL, 0x40000000ULL}) {
        reset();
        tables[0][(kVirt >> 39U) & 511] = 0x1003;
        const uint64_t flags = kNx | 0x118B; // Global, PAT, huge, write-through.
        if (huge_size == 0x40000000ULL) {
            tables[1][(kVirt >> 30U) & 511] = (kPhys & ~(huge_size - 1)) | flags;
            next_frame = 2;
        } else {
            tables[1][(kVirt >> 30U) & 511] = 0x2003;
            tables[2][(kVirt >> 21U) & 511] = (kPhys & ~(huge_size - 1)) | flags;
            next_frame = 3;
        }
        assert(vmm_map_mmio_page(kVirt, kPhys));
        check_mapping();
        const uint64_t index = (kVirt >> 12U) & 511;
        const uint64_t neighbor = (index + 1) % 512;
        assert(leaves()[neighbor] ==
               (((kPhys & ~0x1FFFFFULL) + neighbor * 4096) | kNx | 0x18B));
        if (huge_size == 0x40000000ULL) {
            const uint64_t pd_index = (kVirt >> 21U) & 511;
            const uint64_t pd_neighbor = (pd_index + 1) % 512;
            assert(directory()[pd_neighbor] ==
                   (((kPhys & ~0x3FFFFFFFULL) + pd_neighbor * 0x200000) | flags));
        }
    }

    reset();
    tables[0][(kVirt >> 39U) & 511] = 0x1003;
    tables[1][(kVirt >> 30U) & 511] = 0x2003;
    tables[2][(kVirt >> 21U) & 511] =
        (kPhys & ~0x1FFFFFULL) | kNx | 0x83;
    next_frame = 3;
    assert(vmm_unmap_page(kVirt));
    assert(leaves()[(kVirt >> 12U) & 511] == 0);
    uint64_t translated_huge = 0;
    assert(!vmm_translate(kVirt, &translated_huge));

    reset();
    allocation_limit = 2;
    assert(!vmm_map_mmio_page(kVirt, kPhys));
    assert(!error.empty() && invalidated == 0);
    allocation_limit = 16;
    error.clear();
    assert(vmm_map_mmio_page(kVirt, kPhys));
    check_mapping();

    reset();
    cr4 = 1ULL << 12U;
    assert(!vmm_map_mmio_page(kVirt, kPhys));
    assert(next_frame == 1 && !error.empty());
    cr4 = 0;
    assert(!vmm_map_mmio_page(kVirt + 1, kPhys));
    assert(!vmm_map_mmio_page(kVirt, kPhys + 1));
    assert(!vmm_map_mmio_page(0x0000800000000000ULL, kPhys));
    assert(next_frame == 1);
    std::puts("PASS: general VMM map/translate/unmap; missing MMIO page, repeated mapping, conflicts, huge-page/PAT preservation, allocation failure, invalid paging/addresses");
}
