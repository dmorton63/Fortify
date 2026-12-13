#include "fortify/systems/boot/boot.h"
#include "fortify/systems/memory/memory.h"
#include "fortify/systems/subsystems/subsystems.h"

#include <cassert>
#include <cstdint>
#include <cstdio>

namespace {
limine_memmap_entry valid_entries[2];
limine_memmap_entry *valid_pointers[2];
limine_memmap_response valid_memmap;
limine_hhdm_response hhdm;

limine_memmap_response *memmap;
limine_hhdm_response *hhdm_response;

void reset() {
    memmap = nullptr;
    hhdm_response = nullptr;
    valid_entries[0] = {0x00100000ULL, 0x00400000ULL, LIMINE_MEMMAP_USABLE};
    valid_entries[1] = {0x10000000ULL, 0x00100000ULL, LIMINE_MEMMAP_RESERVED};
    valid_pointers[0] = &valid_entries[0];
    valid_pointers[1] = &valid_entries[1];
    valid_memmap = {0, 2, valid_pointers};
    hhdm = {0, 0};
}
}

limine_memmap_response *boot_memmap_response(void) { return memmap; }
limine_hhdm_response *boot_hhdm_response(void) { return hhdm_response; }
limine_framebuffer_response *boot_framebuffer_response(void) { return nullptr; }
void log_info(const char *) {}
void log_warn(const char *) {}
void log_error(const char *) {}

int main() {
    reset();
    memmap = &valid_memmap;
    hhdm_response = &hhdm;
    assert(memory_init());
    assert(pmm_ready());
    assert(vmm_ready());
    uint64_t frame = 0;
    assert(pmm_alloc_frame(&frame));
    assert(frame == 0x00100000ULL);
    assert(pmm_free_frame(frame));

    reset();
    memmap = nullptr;
    hhdm_response = &hhdm;
    assert(!memory_init());
    assert(!pmm_ready());

    reset();
    valid_memmap.entry_count = UINT64_MAX;
    memmap = &valid_memmap;
    hhdm_response = &hhdm;
    assert(!memory_init());

    reset();
    valid_pointers[0] = reinterpret_cast<limine_memmap_entry *>(1);
    valid_memmap.entry_count = 1;
    memmap = &valid_memmap;
    hhdm_response = &hhdm;
    assert(!memory_init());

    std::puts("PASS: valid memmap ranges; missing, over-capacity, and invalid-pointer memmaps");
}
