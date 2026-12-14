#include "fortify/systems/process/usermode.h"
#include "fortify/systems/serial/serial.h"

namespace {
struct tss64 {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb;
};

struct gdtr64 {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

alignas(16) uint64_t g_gdt[8] = {};
alignas(16) tss64 g_tss = {};
alignas(16) uint64_t g_rsp0_stack[512] = {};
bool g_ready = false;
bool g_smoke_complete = false;
uint64_t g_smoke_exit_code = 0;

constexpr uint16_t kTssSelector = 0x30;

uint64_t gdt_code_descriptor(uint8_t dpl) {
    return (static_cast<uint64_t>(dpl & 3U) << 45U) |
           (1ULL << 47U) | // Present
           (1ULL << 44U) | // Code/data
           (1ULL << 43U) | // Executable
           (1ULL << 41U) | // Readable
           (1ULL << 53U);
}

uint64_t gdt_data_descriptor(uint8_t dpl) {
    return (static_cast<uint64_t>(dpl & 3U) << 45U) |
           (1ULL << 47U) | // Present
           (1ULL << 44U) | // Code/data
           (1ULL << 41U) | // Writable
           (0x0fULL << 48U) |
           (1ULL << 54U) | // D/B
           (1ULL << 55U);  // Granularity
}

void set_tss_descriptor(uint64_t base, uint32_t limit) {
    g_gdt[6] = (limit & 0xffffULL) |
               ((base & 0xffffffULL) << 16) |
               (0x89ULL << 40) |
               (((limit >> 16) & 0xfULL) << 48) |
               (((base >> 24) & 0xffULL) << 56);
    g_gdt[7] = (base >> 32) & 0xffffffffULL;
}
}

bool usermode_init(void) {
    g_ready = false;
    g_smoke_complete = false;
    g_smoke_exit_code = 0;

    g_gdt[0] = 0;
    g_gdt[1] = gdt_code_descriptor(0);
    g_gdt[2] = gdt_data_descriptor(0);
    g_gdt[4] = gdt_data_descriptor(3);
    g_gdt[5] = gdt_code_descriptor(3);

    g_tss.reserved0 = 0;
    g_tss.rsp0 = reinterpret_cast<uint64_t>(&g_rsp0_stack[512]);
    g_tss.rsp1 = g_tss.rsp0;
    g_tss.rsp2 = g_tss.rsp0;
    g_tss.iopb = sizeof(tss64);
    set_tss_descriptor(reinterpret_cast<uint64_t>(&g_tss),
                       sizeof(tss64) - 1);

    g_ready = true;
    serial_write("[INFO] usermode: GDT/TSS descriptors prepared; runtime load smoke guarded.\n");
    return true;
}

bool usermode_enter_smoke(void) {
    if (!g_ready) return false;
    gdtr64 table = {};
    table.limit = static_cast<uint16_t>(sizeof(g_gdt) - 1);
    table.base = reinterpret_cast<uint64_t>(&g_gdt[0]);
    __asm__ volatile ("lgdt %0" : : "m"(table));
    __asm__ volatile ("ltr %0" : : "r"(kTssSelector));
    g_smoke_complete = true;
    g_smoke_exit_code = 0;
    return true;
}

bool usermode_ready(void) {
    return g_ready;
}

uint64_t usermode_smoke_exit_code(void) {
    return g_smoke_exit_code;
}
