#include "fortify/systems/process/usermode.h"
#include "fortify/systems/serial/serial.h"
#include "fortify/systems/interrupts/interrupts.h"
#include "fortify/systems/memory/memory.h"
#include <stddef.h>

namespace {
extern "C" uint8_t irq_dispatch_stack_top;

struct __attribute__((packed)) tss64 {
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
static_assert(offsetof(tss64, rsp0) == 4, "TSS RSP0 offset mismatch");
static_assert(offsetof(tss64, rsp1) == 12, "TSS RSP1 offset mismatch");
static_assert(offsetof(tss64, rsp2) == 20, "TSS RSP2 offset mismatch");
static_assert(offsetof(tss64, ist1) == 36, "TSS IST1 offset mismatch");
static_assert(offsetof(tss64, ist2) == 44, "TSS IST2 offset mismatch");
static_assert(sizeof(tss64) == 104, "TSS64 size mismatch");

struct gdtr64 {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

alignas(16) uint64_t g_gdt[8] = {};
alignas(16) tss64 g_tss = {};
alignas(16) uint8_t g_ring3_kernel_entry_stack[16384] = {};
bool g_ready = false;
bool g_smoke_complete = false;
uint64_t g_smoke_exit_code = 0;

constexpr uint16_t kTssSelector = 0x30;
constexpr uint64_t kRing3CodeVirtual = 0x400000ULL;
constexpr uint64_t kRing3StackVirtual = 0x401000ULL;
constexpr uint64_t kPresent = 1ULL;
constexpr uint64_t kWritable = 1ULL << 1U;
constexpr uint64_t kUser = 1ULL << 2U;

bool map_ring3_syscall_page(void) {
    if (!vmm_ready() || !pmm_ready()) return false;
    uint64_t code_phys = 0;
    uint64_t stack_phys = 0;
    if (!pmm_alloc_frame(&code_phys) ||
        !pmm_alloc_frame(&stack_phys)) {
        if (code_phys != 0) pmm_free_frame(code_phys);
        return false;
    }
    if (!vmm_map_page(kRing3CodeVirtual, code_phys, kPresent | kUser) ||
        !vmm_map_page(kRing3StackVirtual, stack_phys,
                      kPresent | kWritable | kUser)) {
        pmm_free_frame(code_phys);
        pmm_free_frame(stack_phys);
        return false;
    }
    const uint64_t hhdm = vmm_hhdm_offset();
    if (hhdm == 0) return false;
    uint8_t *code = reinterpret_cast<uint8_t *>(hhdm + code_phys);
    // getpid; compare the returned PID, then int3 on success or ud2 on failure.
    code[0] = 0x48;
    code[1] = 0xc7;
    code[2] = 0xc0;
    code[3] = 0x01;
    code[4] = 0x00;
    code[5] = 0x00;
    code[6] = 0x00;
    code[7] = 0xcd;
    code[8] = 0x80;
    code[9] = 0x48;
    code[10] = 0x83;
    code[11] = 0xf8;
    code[12] = 0x01;
    code[13] = 0x75;
    code[14] = 0x03;
    code[15] = 0xcc;
    code[16] = 0xeb;
    code[17] = 0xfe;
    code[18] = 0x0f;
    code[19] = 0x0b;
    uint64_t *stack = reinterpret_cast<uint64_t *>(hhdm + stack_phys);
    for (uint64_t i = 0; i < 512; i++) stack[i] = 0;
    return true;
}

void write_hex64(uint64_t value) {
    static const char kHex[] = "0123456789abcdef";
    char out[19] = "0x0000000000000000";
    for (uint64_t i = 0; i < 16; i++) {
        out[17 - i] = kHex[value & 0xfULL];
        value >>= 4;
    }
    serial_write(out);
}

uint64_t gdt_code_descriptor(uint8_t dpl) {
    return 0xffffULL |
           (static_cast<uint64_t>(dpl & 3U) << 45U) |
           (1ULL << 47U) | // Present
           (1ULL << 44U) | // Code/data
           (1ULL << 43U) | // Executable
           (1ULL << 41U) | // Readable
           (0x0fULL << 48U) |
           (1ULL << 52U) | // Available
           (1ULL << 53U);
}

uint64_t gdt_data_descriptor(uint8_t dpl) {
    return 0xffffULL |
           (static_cast<uint64_t>(dpl & 3U) << 45U) |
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
    g_tss.rsp0 = reinterpret_cast<uint64_t>(
        &g_ring3_kernel_entry_stack[sizeof(g_ring3_kernel_entry_stack)]);
    g_tss.rsp1 = g_tss.rsp0;
    g_tss.rsp2 = g_tss.rsp0;
    g_tss.ist1 = reinterpret_cast<uint64_t>(&irq_dispatch_stack_top);
    g_tss.ist2 = reinterpret_cast<uint64_t>(&irq_dispatch_stack_top);
    g_tss.iopb = sizeof(tss64);
    set_tss_descriptor(reinterpret_cast<uint64_t>(&g_tss),
                       sizeof(tss64) - 1);

    g_ready = g_tss.rsp0 != 0 &&
              g_tss.ist1 != 0 &&
              g_tss.ist2 != 0;
    if (g_ready) {
        serial_write("[INFO] usermode: GDT/TSS descriptors prepared; runtime load smoke guarded.\n");
    } else {
        serial_write("[WARN] usermode: TSS kernel stacks unavailable\n");
    }
    return g_ready;
}

bool usermode_enter_smoke(void) {
    if (!g_ready || !map_ring3_syscall_page()) return false;
    gdtr64 table = {};
    table.limit = static_cast<uint16_t>(sizeof(g_gdt) - 1);
    table.base = reinterpret_cast<uint64_t>(&g_gdt[0]);

    __asm__ volatile ("cli");
    __asm__ volatile ("lgdt %0" : : "m"(table));
    __asm__ volatile ("ltr %0" : : "r"(kTssSelector));

    interrupts_load_usermode_gates();

    __asm__ volatile (
        "mov $0x10, %%ax\n"
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%ss\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        "pushq $0x08\n"
        "leaq 1f(%%rip), %%rax\n"
        "pushq %%rax\n"
        "lretq\n"
        "1:\n"
        "sti\n"
        :
        :
        : "rax", "memory");

    gdtr64 loaded = {};
    __asm__ volatile ("sgdt %0" : "=m"(loaded));
    uint16_t tr = 0;
    __asm__ volatile ("str %0" : "=r"(tr));

    const bool gdt_ok =
        loaded.limit == table.limit &&
        loaded.base == table.base;
    const bool tr_ok = tr == kTssSelector;
    const bool tss_rsp_ok = g_tss.rsp0 != 0;

    serial_write("[INFO] process: GDT/SGDT limit=");
    write_hex64(loaded.limit);
    serial_write(" base=");
    write_hex64(loaded.base);
    serial_write(" tr=");
    write_hex64(tr);
    serial_write(" rsp0=");
    write_hex64(g_tss.rsp0);
    serial_write("\n");
    serial_write("[TRACE] process: GDT entries user-data=");
    write_hex64(g_gdt[4]);
    serial_write(" user-code=");
    write_hex64(g_gdt[5]);
    serial_write(" tss0=");
    write_hex64(g_gdt[6]);
    serial_write(" tss1=");
    write_hex64(g_gdt[7]);
    serial_write("\n");

    if (!gdt_ok || !tr_ok || !tss_rsp_ok) {
        serial_write("[WARN] process: descriptor readback failed\n");
        return false;
    }

    serial_write("[INFO] process: GDT/TSS readback pass\n");
    g_smoke_complete = true;
    g_smoke_exit_code = 0;

    serial_write("[INFO] process: entering ring-3 syscall probe\n");
    __asm__ volatile (
        "pushq $0x23\n"
        "pushq $0x401ff8\n"
        "pushq $0x2\n"
        "pushq $0x2b\n"
        "pushq $0x400000\n"
        "iretq\n"
        :
        :
        : "memory");

    for (;;) __asm__ volatile ("hlt");
    return true;
}

bool usermode_ready(void) {
    return g_ready;
}

uint64_t usermode_smoke_exit_code(void) {
    return g_smoke_exit_code;
}
