#include "fortify/systems/process/usermode.h"
#include "fortify/systems/serial/serial.h"
#include "fortify/systems/interrupts/interrupts.h"
#include "fortify/systems/memory/memory.h"
#include <stddef.h>

extern "C" uint64_t ring3_smoke_enter(void);
extern "C" volatile uint64_t g_ring3_smoke_frame_valid;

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
alignas(16) uint8_t g_restore_gdt[65536] = {};
bool g_ready = false;
bool g_smoke_complete = false;
bool g_ring3_mapped = false;
uint32_t g_smoke_active = 0;
uint64_t g_smoke_exit_code = 0;

constexpr uint16_t kTssSelector = 0x30;
constexpr uint64_t kRing3CodeVirtual = 0x400000ULL;
constexpr uint64_t kRing3StackVirtual = 0x401000ULL;
constexpr uint64_t kPresent = 1ULL;
constexpr uint64_t kWritable = 1ULL << 1U;
constexpr uint64_t kUser = 1ULL << 2U;
constexpr uint32_t kMsrFsBase = 0xc0000100U;
constexpr uint32_t kMsrGsBase = 0xc0000101U;

uint64_t read_msr(uint32_t msr) {
    uint32_t lo = 0, hi = 0;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return (static_cast<uint64_t>(hi) << 32U) | lo;
}

void write_msr(uint32_t msr, uint64_t value) {
    __asm__ volatile ("wrmsr" : : "c"(msr), "a"(static_cast<uint32_t>(value)),
                      "d"(static_cast<uint32_t>(value >> 32U)) : "memory");
}

bool map_ring3_syscall_page(void) {
    if (g_ring3_mapped) return true;
    if (!vmm_ready() || !pmm_ready()) return false;
    uint64_t code_phys = 0;
    uint64_t stack_phys = 0;
    if (!pmm_alloc_frame(&code_phys) ||
        !pmm_alloc_frame(&stack_phys)) {
        if (code_phys != 0) pmm_free_frame(code_phys);
        return false;
    }
    if (!vmm_map_page(kRing3CodeVirtual, code_phys, kPresent | kUser)) {
        pmm_free_frame(code_phys);
        pmm_free_frame(stack_phys);
        return false;
    }
    if (!vmm_map_page(kRing3StackVirtual, stack_phys,
                      kPresent | kWritable | kUser)) {
        if (vmm_unmap_page(kRing3CodeVirtual)) {
            pmm_free_frame(code_phys);
        } else {
            serial_write("[WARN] usermode: unable to unmap failed probe code page\n");
        }
        pmm_free_frame(stack_phys);
        return false;
    }
    const uint64_t hhdm = vmm_hhdm_offset();
    if (hhdm == 0) return false;
    uint8_t *code = reinterpret_cast<uint8_t *>(hhdm + code_phys);
    // getpid; pass the comparison result in EBX to the int3 completion trap.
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
    code[13] = 0x0f;
    code[14] = 0x95;
    code[15] = 0xc3;
    code[16] = 0x0f;
    code[17] = 0xb6;
    code[18] = 0xdb;
    code[19] = 0xcc;
    uint64_t *stack = reinterpret_cast<uint64_t *>(hhdm + stack_phys);
    for (uint64_t i = 0; i < 512; i++) stack[i] = 0;
    g_ring3_mapped = true;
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

bool prepare_tss_restore(const gdtr64 &original, uint16_t selector) {
    if ((selector & 7U) != 0 || selector == 0 ||
        static_cast<uint32_t>(selector) + 15U > original.limit) {
        return false;
    }
    const uint8_t *descriptor =
        reinterpret_cast<const uint8_t *>(original.base + selector);
    const uint8_t type = descriptor[5] & 0x0fU;
    if ((descriptor[5] & 0x90U) != 0x80U || (type != 9U && type != 11U)) {
        return false;
    }
    for (uint16_t i = 0; i < 16; i++) {
        g_restore_gdt[selector + i] = descriptor[i];
    }
    // LTR requires an available TSS descriptor, even if the original is busy.
    g_restore_gdt[selector + 5U] &= ~0x02U;
    return true;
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
    if (__atomic_exchange_n(&g_smoke_active, 1, __ATOMIC_ACQUIRE) != 0) {
        serial_write("[WARN] process: usermode smoke already active\n");
        return false;
    }
    if (!g_ready || !map_ring3_syscall_page()) {
        serial_write("[WARN] process: usermode smoke pages unavailable\n");
        __atomic_store_n(&g_smoke_active, 0, __ATOMIC_RELEASE);
        return false;
    }
    g_smoke_complete = false;
    g_smoke_exit_code = 1;
    g_ring3_smoke_frame_valid = 0;

    uint64_t original_flags = 0;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(original_flags) : : "memory");
    gdtr64 original_gdt = {};
    gdtr64 original_idt = {};
    uint16_t original_cs = 0, original_ss = 0, original_ds = 0;
    uint16_t original_es = 0, original_fs = 0, original_gs = 0, original_tr = 0;
    __asm__ volatile ("sgdt %0" : "=m"(original_gdt));
    __asm__ volatile ("sidt %0" : "=m"(original_idt));
    __asm__ volatile ("mov %%cs, %0" : "=r"(original_cs));
    __asm__ volatile ("mov %%ss, %0" : "=r"(original_ss));
    __asm__ volatile ("mov %%ds, %0" : "=r"(original_ds));
    __asm__ volatile ("mov %%es, %0" : "=r"(original_es));
    __asm__ volatile ("mov %%fs, %0" : "=r"(original_fs));
    __asm__ volatile ("mov %%gs, %0" : "=r"(original_gs));
    __asm__ volatile ("str %0" : "=r"(original_tr));
    const uint64_t original_fs_base = read_msr(kMsrFsBase);
    const uint64_t original_gs_base = read_msr(kMsrGsBase);
    if (!prepare_tss_restore(original_gdt, original_tr)) {
        serial_write("[WARN] process: original task register cannot be restored\n");
        __atomic_store_n(&g_smoke_active, 0, __ATOMIC_RELEASE);
        if ((original_flags & (1ULL << 9U)) != 0) __asm__ volatile ("sti" : : : "memory");
        return false;
    }

    gdtr64 table = {};
    table.limit = static_cast<uint16_t>(sizeof(g_gdt) - 1);
    table.base = reinterpret_cast<uint64_t>(&g_gdt[0]);

    set_tss_descriptor(reinterpret_cast<uint64_t>(&g_tss), sizeof(tss64) - 1);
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

    bool ok = false;
    if (!gdt_ok || !tr_ok || !tss_rsp_ok) {
        serial_write("[WARN] process: descriptor readback failed\n");
    } else {
        serial_write("[INFO] process: GDT/TSS readback pass\n");
        serial_write("[INFO] process: entering ring-3 syscall probe\n");
        g_smoke_exit_code = ring3_smoke_enter();
        g_smoke_complete = true;
        if (g_ring3_smoke_frame_valid == 0 && g_smoke_exit_code == 0) {
            g_smoke_exit_code = 1;
        }
        ok = g_smoke_exit_code == 0;
    }

    __asm__ volatile (
        "lgdt %0\n"
        "pushq %1\n"
        "leaq 1f(%%rip), %%rax\n"
        "pushq %%rax\n"
        "lretq\n"
        "1:\n"
        :
        : "m"(original_gdt), "r"(static_cast<uint64_t>(original_cs))
        : "rax", "memory");
    __asm__ volatile (
        "movw %0, %%ss\n"
        "movw %1, %%ds\n"
        "movw %2, %%es\n"
        "movw %3, %%fs\n"
        "movw %4, %%gs\n"
        :
        : "r"(original_ss), "r"(original_ds), "r"(original_es),
          "r"(original_fs), "r"(original_gs)
        : "memory");
    write_msr(kMsrFsBase, original_fs_base);
    write_msr(kMsrGsBase, original_gs_base);
    gdtr64 restore_gdt = {};
    restore_gdt.limit = static_cast<uint16_t>(original_tr + 15U);
    restore_gdt.base = reinterpret_cast<uint64_t>(&g_restore_gdt[0]);
    // Restore TR through a private available descriptor without modifying the boot GDT.
    __asm__ volatile (
        "lgdt %0\n"
        "ltr %1\n"
        "lgdt %2\n"
        "lidt %3\n"
        :
        : "m"(restore_gdt), "r"(original_tr), "m"(original_gdt), "m"(original_idt)
        : "memory");

    __atomic_store_n(&g_smoke_active, 0, __ATOMIC_RELEASE);
    if ((original_flags & (1ULL << 9U)) != 0) __asm__ volatile ("sti" : : : "memory");
    return ok;
}

bool usermode_ready(void) {
    return g_ready;
}

uint64_t usermode_smoke_exit_code(void) {
    return g_smoke_exit_code;
}
