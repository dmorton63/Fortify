#include "fortify/systems/memory/memory.h"
#include "fortify/systems/logging/log.h"

namespace {
constexpr uint64_t kPresent = 1ULL;
constexpr uint64_t kWritable = 1ULL << 1U;
constexpr uint64_t kUser = 1ULL << 2U;
constexpr uint64_t kPwt = 1ULL << 3U;
constexpr uint64_t kPcd = 1ULL << 4U;
constexpr uint64_t kHuge = 1ULL << 7U;
constexpr uint64_t kHugePat = 1ULL << 12U;
constexpr uint64_t kNx = 1ULL << 63U;
constexpr uint64_t kAddressMask = 0x000FFFFFFFFFF000ULL;
constexpr uint64_t kPageSize = 4096;

#ifdef FORTIFY_MMIO_HOST_TEST
extern "C" uint64_t fortify_mmio_test_cr3(void);
extern "C" uint64_t fortify_mmio_test_cr4(void);
extern "C" void fortify_mmio_test_invalidate(uint64_t);
uint64_t read_cr3() { return fortify_mmio_test_cr3(); }
uint64_t read_cr4() { return fortify_mmio_test_cr4(); }
void invalidate(uint64_t virt) { fortify_mmio_test_invalidate(virt); }
#else
uint64_t read_cr3() {
    uint64_t value;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(value));
    return value;
}
uint64_t read_cr4() {
    uint64_t value;
    __asm__ volatile ("mov %%cr4, %0" : "=r"(value));
    return value;
}
void invalidate(uint64_t virt) {
    __asm__ volatile ("invlpg (%0)" : : "r"(virt) : "memory");
}
#endif

bool next_table(volatile uint64_t *entry, uint64_t huge_size,
                volatile uint64_t **out_table) {
    const uint64_t old = *entry;
    if ((old & kPresent) == 0 || ((old & kHuge) != 0 && huge_size != 0)) {
        uint64_t phys = 0;
        if (!pmm_alloc_frame(&phys)) return false;
        volatile uint64_t *table =
            reinterpret_cast<volatile uint64_t *>(vmm_hhdm_offset() + phys);
        for (uint64_t i = 0; i < 512; i++) table[i] = 0;
        if ((old & kPresent) != 0) {
            const uint64_t base = old & kAddressMask & ~(huge_size - 1U);
            uint64_t flags = (old & ~kAddressMask) | (old & kHugePat);
            if (huge_size == 0x200000ULL) {
                // A 4 KiB PTE uses bit 7 for PAT, not bit 12 or the huge bit.
                flags &= ~(kHuge | kHugePat);
                if ((old & kHugePat) != 0) flags |= 1ULL << 7U;
            }
            for (uint64_t i = 0; i < 512; i++)
                table[i] = (base + i * (huge_size / 512U)) | flags;
        }
        __atomic_thread_fence(__ATOMIC_RELEASE);
        *entry = phys | kPresent | kWritable | (old & (kUser | kNx));
    } else if ((old & kWritable) == 0 || (huge_size == 0 && (old & kHuge) != 0)) {
        return false;
    }
    *out_table = reinterpret_cast<volatile uint64_t *>(
        vmm_hhdm_offset() + (*entry & kAddressMask));
    return true;
}
}

bool vmm_map_mmio_page(uint64_t virt_addr, uint64_t phys_addr) {
    if (!vmm_ready() || !pmm_ready() || vmm_hhdm_offset() == 0 ||
        (virt_addr & (kPageSize - 1U)) != 0 ||
        (phys_addr & ~kAddressMask) != 0 ||
        ((virt_addr >> 47U) != 0 && (virt_addr >> 47U) != 0x1FFFFU)) {
        log_error("memory: invalid MMIO mapping request or memory subsystem not ready.");
        return false;
    }
    if ((read_cr4() & (1ULL << 12U)) != 0) {
        log_error("memory: MMIO mapping requires four-level paging.");
        return false;
    }
    volatile uint64_t *pml4 = reinterpret_cast<volatile uint64_t *>(
        vmm_hhdm_offset() + (read_cr3() & kAddressMask));
    volatile uint64_t *pdpt = nullptr;
    volatile uint64_t *pd = nullptr;
    volatile uint64_t *pt = nullptr;
    if (!next_table(&pml4[(virt_addr >> 39U) & 0x1FFU], 0, &pdpt) ||
        !next_table(&pdpt[(virt_addr >> 30U) & 0x1FFU], 0x40000000ULL, &pd) ||
        !next_table(&pd[(virt_addr >> 21U) & 0x1FFU], 0x200000ULL, &pt)) {
        log_error("memory: unable to allocate or access MMIO page tables.");
        return false;
    }
    volatile uint64_t *leaf = &pt[(virt_addr >> 12U) & 0x1FFU];
    if ((*leaf & kPresent) != 0 && (*leaf & kAddressMask) != phys_addr) {
        log_error("memory: MMIO mapping conflicts with an existing physical page.");
        return false;
    }
    *leaf = phys_addr | kPresent | kWritable | kPwt | kPcd;
    invalidate(virt_addr);
    return true;
}

bool vmm_map_page(uint64_t virt_addr, uint64_t phys_addr, uint64_t flags) {
    if (!vmm_ready() || !pmm_ready() || vmm_hhdm_offset() == 0 ||
        (virt_addr & (kPageSize - 1U)) != 0 ||
        (phys_addr & ~kAddressMask) != 0 ||
        ((virt_addr >> 47U) != 0 && (virt_addr >> 47U) != 0x1FFFFU)) {
        return false;
    }
    if ((read_cr4() & (1ULL << 12U)) != 0) {
        log_error("memory: general mapping requires four-level paging.");
        return false;
    }

    volatile uint64_t *pml4 = reinterpret_cast<volatile uint64_t *>(
        vmm_hhdm_offset() + (read_cr3() & kAddressMask));
    volatile uint64_t *pdpt = nullptr;
    volatile uint64_t *pd = nullptr;
    volatile uint64_t *pt = nullptr;
    if (!next_table(&pml4[(virt_addr >> 39U) & 0x1FFU], 0, &pdpt) ||
        !next_table(&pdpt[(virt_addr >> 30U) & 0x1FFU], 0x40000000ULL, &pd) ||
        !next_table(&pd[(virt_addr >> 21U) & 0x1FFU], 0x200000ULL, &pt)) {
        log_error("memory: unable to allocate or access page tables.");
        return false;
    }
    if ((flags & kUser) != 0) {
        pml4[(virt_addr >> 39U) & 0x1FFU] |= kUser;
        pdpt[(virt_addr >> 30U) & 0x1FFU] |= kUser;
        pd[(virt_addr >> 21U) & 0x1FFU] |= kUser;
    }

    uint64_t leaf_flags = kPresent |
                          (flags & (kWritable | kUser | kPwt | kPcd | kNx));
    if ((flags & kHuge) != 0) {
        leaf_flags &= ~kHuge;
    }
    volatile uint64_t *leaf = &pt[(virt_addr >> 12U) & 0x1FFU];
    *leaf = phys_addr | leaf_flags;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    invalidate(virt_addr);
    return true;
}

bool vmm_unmap_page(uint64_t virt_addr) {
    if (!vmm_ready() || vmm_hhdm_offset() == 0 ||
        (virt_addr & (kPageSize - 1U)) != 0 ||
        ((virt_addr >> 47U) != 0 && (virt_addr >> 47U) != 0x1FFFFU)) {
        return false;
    }
    if ((read_cr4() & (1ULL << 12U)) != 0) {
        log_error("memory: unmapping requires four-level paging.");
        return false;
    }

    volatile uint64_t *pml4 = reinterpret_cast<volatile uint64_t *>(
        vmm_hhdm_offset() + (read_cr3() & kAddressMask));
    uint64_t pml4e = pml4[(virt_addr >> 39U) & 0x1FFU];
    if ((pml4e & kPresent) == 0) {
        return true;
    }
    volatile uint64_t *pdpt =
        reinterpret_cast<volatile uint64_t *>(vmm_hhdm_offset() + (pml4e & kAddressMask));
    uint64_t pdpte = pdpt[(virt_addr >> 30U) & 0x1FFU];
    if ((pdpte & kPresent) == 0) {
        return true;
    }
    volatile uint64_t *pd = nullptr;
    if ((pdpte & kHuge) != 0) {
        if (!next_table(&pdpt[(virt_addr >> 30U) & 0x1FFU],
                        0x40000000ULL,
                        &pd)) {
            return false;
        }
    } else {
        pd = reinterpret_cast<volatile uint64_t *>(
            vmm_hhdm_offset() + (pdpte & kAddressMask));
    }
    uint64_t pde = pd[(virt_addr >> 21U) & 0x1FFU];
    if ((pde & kPresent) == 0) {
        return true;
    }
    volatile uint64_t *pt = nullptr;
    if ((pde & kHuge) != 0) {
        if (!next_table(&pd[(virt_addr >> 21U) & 0x1FFU],
                        0x200000ULL,
                        &pt)) {
            return false;
        }
    } else {
        pt = reinterpret_cast<volatile uint64_t *>(
            vmm_hhdm_offset() + (pde & kAddressMask));
    }
    pt[(virt_addr >> 12U) & 0x1FFU] = 0;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    invalidate(virt_addr);
    return true;
}

bool vmm_translate(uint64_t virt_addr, uint64_t *out_phys_addr) {
    if (!vmm_ready() || vmm_hhdm_offset() == 0 || out_phys_addr == 0 ||
        ((virt_addr >> 47U) != 0 && (virt_addr >> 47U) != 0x1FFFFU)) {
        return false;
    }
    if ((read_cr4() & (1ULL << 12U)) != 0) {
        return false;
    }

    volatile uint64_t *pml4 = reinterpret_cast<volatile uint64_t *>(
        vmm_hhdm_offset() + (read_cr3() & kAddressMask));
    uint64_t pml4e = pml4[(virt_addr >> 39U) & 0x1FFU];
    if ((pml4e & kPresent) == 0) {
        return false;
    }
    volatile uint64_t *pdpt =
        reinterpret_cast<volatile uint64_t *>(vmm_hhdm_offset() + (pml4e & kAddressMask));
    uint64_t pdpte = pdpt[(virt_addr >> 30U) & 0x1FFU];
    if ((pdpte & kPresent) == 0) {
        return false;
    }
    if ((pdpte & kHuge) != 0) {
        *out_phys_addr = (pdpte & kAddressMask & ~0x3FFFFFFFULL) +
                         (virt_addr & 0x3FFFFFFFULL);
        return true;
    }
    volatile uint64_t *pd =
        reinterpret_cast<volatile uint64_t *>(vmm_hhdm_offset() + (pdpte & kAddressMask));
    uint64_t pde = pd[(virt_addr >> 21U) & 0x1FFU];
    if ((pde & kPresent) == 0) {
        return false;
    }
    if ((pde & kHuge) != 0) {
        *out_phys_addr = (pde & kAddressMask & ~0x1FFFFFULL) +
                         (virt_addr & 0x1FFFFFULL);
        return true;
    }
    volatile uint64_t *pt =
        reinterpret_cast<volatile uint64_t *>(vmm_hhdm_offset() + (pde & kAddressMask));
    uint64_t pte = pt[(virt_addr >> 12U) & 0x1FFU];
    if ((pte & kPresent) == 0) {
        return false;
    }
    *out_phys_addr = (pte & kAddressMask) + (virt_addr & (kPageSize - 1U));
    return true;
}
