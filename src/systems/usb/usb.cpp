#include "fortify/systems/logging/log.h"
#include "fortify/systems/memory/memory.h"
#include "fortify/systems/scheduler/scheduler.h"
#include "fortify/systems/kernel/kernel_string.h"
#include "fortify/systems/serial/serial.h"
#include "fortify/systems/subsystems/subsystems.h"

namespace {
constexpr uint64_t kPageSize = 4096;
constexpr uint32_t kXhciMaxControllers = 4;
constexpr uint32_t kXhciEventTrbs = 16;
constexpr uint64_t kXhciPollTicks = 500;

struct xhci_controller {
    bool present;
    bool initialized;
    bool noop_complete;
    uint8_t bus;
    uint8_t device;
    uint8_t function;
    uint16_t vendor;
    uint16_t device_id;
    uint64_t mmio_phys;
    uint64_t mmio_virt;
    uint32_t mmio_size;
    uint32_t cap_length;
    uint32_t hcsparams1;
    uint32_t hccparams1;
    uint64_t dcbaa_phys;
    uint64_t dcbaa_virt;
    uint64_t command_phys;
    uint64_t command_virt;
    uint64_t event_phys;
    uint64_t event_virt;
    uint64_t erst_phys;
    uint64_t erst_virt;
    uint32_t event_consumer_index;
    uint8_t event_cycle_state;
};

struct xhci_trb {
    uint64_t parameter;
    uint32_t status;
    uint32_t control;
};

xhci_controller g_xhci_controllers[kXhciMaxControllers] = {};
uint32_t g_xhci_controller_count = 0;

uint32_t pci_read32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset) {
    const uint32_t address = (1U << 31U) |
                             (static_cast<uint32_t>(bus) << 16U) |
                             (static_cast<uint32_t>(device) << 11U) |
                             (static_cast<uint32_t>(function) << 8U) |
                             (offset & 0xFCU);
    uint32_t value;
    __asm__ volatile ("outl %0, %1" : : "a"(address), "Nd"(static_cast<uint16_t>(0xCF8)));
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(static_cast<uint16_t>(0xCFC)));
    return value;
}

void pci_write32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset, uint32_t value) {
    const uint32_t address = (1U << 31U) |
                             (static_cast<uint32_t>(bus) << 16U) |
                             (static_cast<uint32_t>(device) << 11U) |
                             (static_cast<uint32_t>(function) << 8U) |
                             (offset & 0xFCU);
    __asm__ volatile ("outl %0, %1" : : "a"(address), "Nd"(static_cast<uint16_t>(0xCF8)));
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(static_cast<uint16_t>(0xCFC)));
}

uint32_t mmio_read32(uint64_t address) {
    return *reinterpret_cast<volatile uint32_t *>(address);
}

void mmio_write32(uint64_t address, uint32_t value) {
    *reinterpret_cast<volatile uint32_t *>(address) = value;
    __asm__ volatile ("": : : "memory");
}

void mmio_write64(uint64_t address, uint64_t value) {
    volatile uint32_t *p = reinterpret_cast<volatile uint32_t *>(address);
    p[0] = static_cast<uint32_t>(value);
    p[1] = static_cast<uint32_t>(value >> 32U);
    __asm__ volatile ("": : : "memory");
}

void zero_page(uint64_t virt) {
    volatile uint64_t *page = reinterpret_cast<volatile uint64_t *>(virt);
    for (uint64_t i = 0; i < kPageSize / 8U; i++) {
        page[i] = 0;
    }
}

bool alloc_dma_page(uint64_t *out_phys, uint64_t *out_virt) {
    if (out_phys == 0 || out_virt == 0) return false;
    if (!pmm_alloc_frame(out_phys)) return false;
    if ((*out_phys & (kPageSize - 1U)) != 0) return false;
    const uint64_t hhdm = vmm_hhdm_offset();
    if (hhdm == 0) return false;
    *out_virt = hhdm + *out_phys;
    zero_page(*out_virt);
    return true;
}

constexpr uint64_t kX64Present = 1ULL;
constexpr uint64_t kX64Writable = 2ULL;
constexpr uint64_t kX64Pwt = 1ULL << 3U;
constexpr uint64_t kX64Pcd = 1ULL << 4U;
constexpr uint64_t kX64Huge = 1ULL << 7U;
constexpr uint64_t kX64AddressMask = 0x000FFFFFFFFFF000ULL;

uint64_t cr3_phys(void) {
    uint64_t value;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(value));
    return value & kX64AddressMask;
}

bool alloc_page_table(uint64_t *out_phys, volatile uint64_t **out_virt) {
    uint64_t phys = 0;
    if (!pmm_alloc_frame(&phys)) return false;
    const uint64_t virt = vmm_hhdm_offset() + phys;
    volatile uint64_t *table = reinterpret_cast<volatile uint64_t *>(virt);
    for (uint64_t i = 0; i < 512; i++) table[i] = 0;
    *out_phys = phys;
    *out_virt = table;
    return true;
}

bool map_mmio_4k(uint64_t virt, uint64_t phys) {
    virt &= ~0xFFFULL;
    phys &= ~0xFFFULL;
    const uint64_t hhdm = vmm_hhdm_offset();
    volatile uint64_t *pml4 = reinterpret_cast<volatile uint64_t *>(hhdm + cr3_phys());

    uint64_t pml4_index = (virt >> 39U) & 0x1FFU;
    if ((pml4[pml4_index] & kX64Present) == 0) {
        uint64_t pdpt_phys;
        volatile uint64_t *pdpt;
        if (!alloc_page_table(&pdpt_phys, &pdpt)) return false;
        pml4[pml4_index] = pdpt_phys | kX64Present | kX64Writable;
    }
    volatile uint64_t *pdpt = reinterpret_cast<volatile uint64_t *>(
        hhdm + (pml4[pml4_index] & kX64AddressMask));

    uint64_t pdpt_index = (virt >> 30U) & 0x1FFU;
    if ((pdpt[pdpt_index] & kX64Present) == 0) {
        uint64_t pd_phys;
        volatile uint64_t *pd;
        if (!alloc_page_table(&pd_phys, &pd)) return false;
        pdpt[pdpt_index] = pd_phys | kX64Present | kX64Writable;
    } else if ((pdpt[pdpt_index] & kX64Huge) != 0) {
        const uint64_t huge_base = pdpt[pdpt_index] & kX64AddressMask & ~0x3FFFFFFFULL;
        uint64_t pd_phys;
        volatile uint64_t *pd;
        if (!alloc_page_table(&pd_phys, &pd)) return false;
        for (uint64_t i = 0; i < 512; i++) {
            pd[i] = (huge_base + i * 0x200000ULL) | kX64Present | kX64Writable;
        }
        pdpt[pdpt_index] = pd_phys | kX64Present | kX64Writable;
    }
    volatile uint64_t *pd = reinterpret_cast<volatile uint64_t *>(
        hhdm + (pdpt[pdpt_index] & kX64AddressMask));

    uint64_t pd_index = (virt >> 21U) & 0x1FFU;
    if ((pd[pd_index] & kX64Present) == 0) {
        uint64_t pt_phys;
        volatile uint64_t *pt;
        if (!alloc_page_table(&pt_phys, &pt)) return false;
        pd[pd_index] = pt_phys | kX64Present | kX64Writable;
    } else if ((pd[pd_index] & kX64Huge) != 0) {
        const uint64_t huge_base = pd[pd_index] & kX64AddressMask & ~0x1FFFFFULL;
        uint64_t pt_phys;
        volatile uint64_t *pt;
        if (!alloc_page_table(&pt_phys, &pt)) return false;
        for (uint64_t i = 0; i < 512; i++) {
            pt[i] = (huge_base + i * 0x1000ULL) | kX64Present | kX64Writable |
                    kX64Pwt | kX64Pcd;
        }
        pd[pd_index] = pt_phys | kX64Present | kX64Writable;
    }
    volatile uint64_t *pt = reinterpret_cast<volatile uint64_t *>(
        hhdm + (pd[pd_index] & kX64AddressMask));

    uint64_t pt_index = (virt >> 12U) & 0x1FFU;
    pt[pt_index] = phys | kX64Present | kX64Writable | kX64Pwt | kX64Pcd;
    __asm__ volatile ("invlpg (%0)" : : "r"(virt) : "memory");
    return true;
}

uint64_t timer_start(void) {
    return timer_ticks();
}

bool timed_out(uint64_t start, uint64_t ticks) {
    const uint64_t now = timer_ticks();
    return now >= start ? (now - start) >= ticks : (now + (~start + 1U)) >= ticks;
}

void cpu_pause(void) {
    __asm__ volatile ("pause" : : : "memory");
}

void log_hex(const char *prefix, uint64_t value) {
    char hex[19];
    kernel_format_hex64(hex, value);
    serial_write(prefix);
    serial_write(hex);
}

void diagnostic_stage(const char *stage) {
#if FORTIFY_BOOT_DIAGNOSTICS
    serial_write("[BOOT] xhci: ");
    serial_write(stage);
    serial_write("\n");
#else
    (void)stage;
#endif
}

bool scan_xhci_controller(void) {
    g_xhci_controller_count = 0;
    for (uint32_t bus = 0; bus < 256 && g_xhci_controller_count < kXhciMaxControllers; bus++) {
        for (uint32_t device = 0; device < 32 && g_xhci_controller_count < kXhciMaxControllers; device++) {
            for (uint32_t function = 0; function < 8 && g_xhci_controller_count < kXhciMaxControllers; function++) {
                const uint32_t vendor_device = pci_read32(static_cast<uint8_t>(bus),
                                                          static_cast<uint8_t>(device),
                                                          static_cast<uint8_t>(function), 0);
                if ((vendor_device & 0xFFFFU) == 0xFFFFU) continue;
                const uint32_t class_rev = pci_read32(static_cast<uint8_t>(bus),
                                                      static_cast<uint8_t>(device),
                                                      static_cast<uint8_t>(function), 8);
                const uint32_t class_code = class_rev >> 8U;
                if ((class_code & 0xFFFFFFU) != 0x0C0330U) continue;
                xhci_controller &c = g_xhci_controllers[g_xhci_controller_count++];
                c.present = true;
                c.bus = static_cast<uint8_t>(bus);
                c.device = static_cast<uint8_t>(device);
                c.function = static_cast<uint8_t>(function);
                c.vendor = static_cast<uint16_t>(vendor_device);
                c.device_id = static_cast<uint16_t>(vendor_device >> 16U);
            }
        }
    }
    return g_xhci_controller_count != 0;
}

bool configure_bar(xhci_controller *c) {
    const uint32_t bar0 = pci_read32(c->bus, c->device, c->function, 0x10);
    if ((bar0 & 1U) != 0) return false;
    uint64_t bar = bar0 & ~0xFU;
    if ((bar0 & 0x6U) == 0x4U) {
        const uint32_t bar1 = pci_read32(c->bus, c->device, c->function, 0x14);
        bar |= static_cast<uint64_t>(bar1) << 32U;
    }
    if (bar == 0) return false;
    const uint16_t command = static_cast<uint16_t>(pci_read32(c->bus, c->device, c->function, 4));
    pci_write32(c->bus, c->device, c->function, 4,
                pci_read32(c->bus, c->device, c->function, 4) | 0x6U);
    c->mmio_phys = bar;
    c->mmio_virt = vmm_hhdm_offset() + bar;
    if (!map_mmio_4k(c->mmio_virt, c->mmio_phys)) {
        serial_write("xhci: MMIO page-table mapping failed\n");
        return false;
    }
    log_hex("xhci: MMIO BAR phys=", c->mmio_phys);
    serial_write(" virt=");
    char virt_hex[19];
    kernel_format_hex64(virt_hex, c->mmio_virt);
    serial_write(virt_hex);
    serial_write("\n");
    (void)command;
    return true;
}

void xhci_handoff(xhci_controller *c) {
    const uint64_t hcc1_addr = c->mmio_virt + 0x10U;
    c->hccparams1 = mmio_read32(hcc1_addr);
    const uint32_t ecp = (c->hccparams1 >> 16U) & 0xFFFFU;
    if (ecp == 0) return;
    uint32_t offset = ecp * 4U;
    for (uint32_t i = 0; i < 64 && offset != 0; i++) {
        const uint32_t legacy = mmio_read32(c->mmio_virt + offset);
        if ((legacy & 0xFFU) == 1U) {
            mmio_write32(c->mmio_virt + offset, legacy | (1U << 24U));
            const uint64_t start = timer_start();
            while (mmio_read32(c->mmio_virt + offset) & (1U << 16U)) {
                if (timed_out(start, 100)) break;
                cpu_pause();
            }
            return;
        }
        offset = ((legacy >> 8U) & 0xFFU) * 4U;
    }
}

bool wait_for_reset(xhci_controller *c) {
    const uint64_t op = c->mmio_virt + c->cap_length;
    mmio_write32(op, mmio_read32(op) & ~1U);
    mmio_write32(op, mmio_read32(op) | 2U);
    const uint64_t start = timer_start();
    while (mmio_read32(op) & 2U) {
        if (timed_out(start, kXhciPollTicks)) return false;
        cpu_pause();
    }
    while (mmio_read32(op + 4U) & (1U << 11U)) {
        if (timed_out(start, kXhciPollTicks)) return false;
        cpu_pause();
    }
    return true;
}

bool initialize_xhci_controller(xhci_controller *c) {
    diagnostic_stage("reading capabilities and mapping registers");
    c->cap_length = mmio_read32(c->mmio_virt) & 0xFFU;
    if (c->cap_length < 0x20U) return false;
    c->hcsparams1 = mmio_read32(c->mmio_virt + 4U);
    c->hccparams1 = mmio_read32(c->mmio_virt + 0x10U);
    const uint32_t dboff = mmio_read32(c->mmio_virt + 0x14U);
    const uint32_t rtsoff = mmio_read32(c->mmio_virt + 0x18U);
    if ((dboff & 0x3U) != 0 || (rtsoff & 0x1FU) != 0) return false;
    if (!map_mmio_4k(c->mmio_virt + (dboff & ~0xFFFU),
                     c->mmio_phys + (dboff & ~0xFFFU))) return false;
    if (!map_mmio_4k(c->mmio_virt + (rtsoff & ~0xFFFU),
                     c->mmio_phys + (rtsoff & ~0xFFFU))) return false;
    diagnostic_stage("ownership handoff");
    xhci_handoff(c);
    diagnostic_stage("halt and reset");
    if (!wait_for_reset(c)) return false;

    diagnostic_stage("allocating DMA structures");
    const uint64_t op = c->mmio_virt + c->cap_length;
    const uint32_t page_size = mmio_read32(op + 8U);
    if ((page_size & 1U) == 0) return false;

    if (!alloc_dma_page(&c->dcbaa_phys, &c->dcbaa_virt)) return false;
    if (!alloc_dma_page(&c->command_phys, &c->command_virt)) return false;
    if (!alloc_dma_page(&c->event_phys, &c->event_virt)) return false;
    if (!alloc_dma_page(&c->erst_phys, &c->erst_virt)) return false;
    c->event_consumer_index = 0;
    c->event_cycle_state = 1;

    const uint32_t hcsparams2 = mmio_read32(c->mmio_virt + 0x08U);
    const uint32_t scratch_low = hcsparams2 & 0x1FU;
    const uint32_t scratch_high = (hcsparams2 >> 21U) & 0x1FU;
    const uint32_t scratch_count = scratch_low | (scratch_high << 5U);
    if (scratch_count != 0) {
        uint64_t scratch_array_phys = 0;
        uint64_t scratch_array_virt = 0;
        if (!alloc_dma_page(&scratch_array_phys, &scratch_array_virt)) return false;
        volatile uint64_t *dcbaa = reinterpret_cast<volatile uint64_t *>(c->dcbaa_virt);
        dcbaa[0] = scratch_array_phys;
        for (uint32_t i = 0; i < scratch_count; i++) {
            uint64_t scratch_phys = 0;
            uint64_t scratch_virt = 0;
            if (!alloc_dma_page(&scratch_phys, &scratch_virt)) return false;
            reinterpret_cast<volatile uint64_t *>(scratch_array_virt)[i] = scratch_phys;
        }
    }
    mmio_write64(op + 0x30U, c->dcbaa_phys);
    mmio_write64(op + 0x18U, c->command_phys | 1U);

    volatile uint64_t *erst = reinterpret_cast<volatile uint64_t *>(c->erst_virt);
    erst[0] = c->event_phys;
    reinterpret_cast<volatile uint32_t *>(c->erst_virt)[2] = kXhciEventTrbs;

    const uint64_t rt = c->mmio_virt + mmio_read32(c->mmio_virt + 0x18U);
    const uint64_t ir0 = rt + 32U;
    mmio_write32(ir0 + 0x00U, mmio_read32(ir0 + 0x00U) & ~2U);
    mmio_write32(ir0 + 0x08U, 1U);
    mmio_write64(ir0 + 0x10U, c->erst_phys);
    mmio_write64(ir0 + 0x18U, c->event_phys);

    const uint32_t max_slots = c->hcsparams1 & 0xFFU;
    mmio_write32(op + 0x38U, max_slots != 0 ? 1U : 0U);

    xhci_trb *command = reinterpret_cast<xhci_trb *>(c->command_virt);
    command[0].parameter = 0;
    command[0].status = 0;
    command[0].control = (23U << 10U) | 1U;
    __asm__ volatile ("": : : "memory");

    diagnostic_stage("starting controller");
    mmio_write32(op, mmio_read32(op) | 1U);
    const uint64_t start = timer_start();
    char status_before_hex[19];
    char crcr_low_hex[19];
    char crcr_high_hex[19];
    kernel_format_hex64(status_before_hex, mmio_read32(op + 4U));
    kernel_format_hex64(crcr_low_hex, mmio_read32(op + 0x18U));
    kernel_format_hex64(crcr_high_hex, mmio_read32(op + 0x1CU));
    serial_write("xhci: pre-NoOp USBSTS=");
    serial_write(status_before_hex);
    serial_write(" CRCR=");
    serial_write(crcr_high_hex);
    serial_write(crcr_low_hex);
    serial_write("\n");
    for (;;) {
        const uint32_t status = mmio_read32(op + 4U);
        if ((status & 1U) == 0 && (status & (1U << 11U)) == 0) break;
        if (timed_out(start, kXhciPollTicks)) return false;
        cpu_pause();
    }

    const uint64_t db = c->mmio_virt + mmio_read32(c->mmio_virt + 0x14U);
    diagnostic_stage("submitting No-Op command");
    mmio_write32(db, 0);

    c->initialized = true;
    return true;
}

void advance_event_ring(xhci_controller *c, uint64_t ir0) {
    c->event_consumer_index++;
    if (c->event_consumer_index == kXhciEventTrbs) {
        c->event_consumer_index = 0;
        c->event_cycle_state ^= 1U;
    }
    const uint64_t next_event = c->event_phys +
                                c->event_consumer_index * sizeof(xhci_trb);
    mmio_write64(ir0 + 0x18U, next_event | (1ULL << 3U));
    mmio_write32(ir0, mmio_read32(ir0) | 1U);
}

bool poll_noop_completion(xhci_controller *c) {
    if (!c->initialized || c->noop_complete) return c->noop_complete;
    volatile xhci_trb *event = reinterpret_cast<volatile xhci_trb *>(c->event_virt);
    const uint64_t rt = c->mmio_virt + mmio_read32(c->mmio_virt + 0x18U);
    const uint64_t ir0 = rt + 32U;
    for (uint32_t i = c->event_consumer_index, processed = 0;
         processed < kXhciEventTrbs; processed++) {
        const uint32_t control = event[i].control;
        if ((control & 1U) != c->event_cycle_state) break;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        const uint32_t trb_type = (control >> 10U) & 0x3FU;
        const uint64_t parameter = event[i].parameter;
        const uint32_t completion_code = (event[i].status >> 24U) & 0xFFU;
        advance_event_ring(c, ir0);
        i = c->event_consumer_index;
        if (trb_type != 33U || parameter != c->command_phys) continue;
        if (completion_code != 1U) {
            log_hex("xhci: hardware No-Op completion failure code=", completion_code);
            serial_write("\n");
            return false;
        }
        c->noop_complete = true;
        const uint64_t erdp = (static_cast<uint64_t>(mmio_read32(ir0 + 0x1CU)) << 32U) |
                              mmio_read32(ir0 + 0x18U);
        log_hex("xhci: event consumer advanced ERDP=", erdp);
        serial_write("\n");
        return true;
    }
    return false;
}

constexpr uint64_t kMaxCpus = 64;
constexpr uint32_t kUsbQueueCapacity = 32;
constexpr uint64_t kUsbBatchPerApJob = 8;
volatile uint64_t g_poll_stride_ticks = 1;
volatile uint64_t g_queue_trigger = 1;

struct usb_event {
    uint8_t source;
};

constexpr uint8_t kUsbEventSourceIrq = 1;
constexpr uint8_t kUsbEventSourceInject = 2;

volatile uint64_t g_usb_host_irq_total = 0;
volatile uint64_t g_usb_host_irq_drop_total = 0;
volatile uint64_t g_usb_ap_deferred_job_total = 0;
volatile uint64_t g_usb_ap_deferred_job_by_cpu[kMaxCpus] = {};
volatile uint64_t g_usb_processed_events_total = 0;
volatile uint64_t g_usb_processed_irq_events_total = 0;
volatile uint64_t g_usb_processed_injected_events_total = 0;
volatile uint64_t g_usb_batches_total = 0;
volatile uint64_t g_next_target_ap = 1;
volatile uint32_t g_usb_head_by_cpu[kMaxCpus] = {};
volatile uint32_t g_usb_tail_by_cpu[kMaxCpus] = {};
volatile uint64_t g_usb_queue_high_water_by_cpu[kMaxCpus] = {};
usb_event g_usb_queue_by_cpu[kMaxCpus][kUsbQueueCapacity] = {};

bool pick_target_ap(uint64_t *out_cpu) {
    if (out_cpu == 0) {
        return false;
    }
    const uint64_t total = smp_total_cpu_count();
    if (total <= 1) {
        return false;
    }
    uint64_t next = __atomic_load_n(&g_next_target_ap, __ATOMIC_RELAXED);
    if (next >= total || next == 0) {
        next = 1;
    }
    *out_cpu = next;
    next++;
    if (next >= total) {
        next = 1;
    }
    __atomic_store_n(&g_next_target_ap, next, __ATOMIC_RELAXED);
    return true;
}

uint32_t queue_depth_for_cpu(uint64_t cpu_index) {
    const uint32_t head = __atomic_load_n(&g_usb_head_by_cpu[cpu_index], __ATOMIC_RELAXED);
    const uint32_t tail = __atomic_load_n(&g_usb_tail_by_cpu[cpu_index], __ATOMIC_RELAXED);
    if (tail >= head) {
        return tail - head;
    }
    return (kUsbQueueCapacity - head) + tail;
}

bool enqueue_usb_event(uint64_t cpu_index, uint8_t source) {
    if (cpu_index >= kMaxCpus) {
        return false;
    }
    const uint32_t tail = __atomic_load_n(&g_usb_tail_by_cpu[cpu_index], __ATOMIC_RELAXED);
    const uint32_t next_tail = (tail + 1) % kUsbQueueCapacity;
    const uint32_t head = __atomic_load_n(&g_usb_head_by_cpu[cpu_index], __ATOMIC_RELAXED);
    if (next_tail == head) {
        return false;
    }
    g_usb_queue_by_cpu[cpu_index][tail].source = source;
    __atomic_store_n(&g_usb_tail_by_cpu[cpu_index], next_tail, __ATOMIC_RELAXED);
    const uint64_t depth = static_cast<uint64_t>(queue_depth_for_cpu(cpu_index));
    uint64_t high_water = __atomic_load_n(&g_usb_queue_high_water_by_cpu[cpu_index], __ATOMIC_RELAXED);
    while (depth > high_water &&
           !__atomic_compare_exchange_n(&g_usb_queue_high_water_by_cpu[cpu_index],
                                        &high_water,
                                        depth,
                                        false,
                                        __ATOMIC_RELAXED,
                                        __ATOMIC_RELAXED)) {
    }
    return true;
}

bool dequeue_usb_event(uint64_t cpu_index, usb_event *out_event) {
    if (cpu_index >= kMaxCpus || out_event == 0) {
        return false;
    }
    const uint32_t head = __atomic_load_n(&g_usb_head_by_cpu[cpu_index], __ATOMIC_RELAXED);
    const uint32_t tail = __atomic_load_n(&g_usb_tail_by_cpu[cpu_index], __ATOMIC_RELAXED);
    if (head == tail) {
        return false;
    }
    *out_event = g_usb_queue_by_cpu[cpu_index][head];
    __atomic_store_n(&g_usb_head_by_cpu[cpu_index], (head + 1) % kUsbQueueCapacity, __ATOMIC_RELAXED);
    return true;
}
}

bool usb_init(void) {
    __atomic_store_n(&g_usb_host_irq_total, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_usb_host_irq_drop_total, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_usb_ap_deferred_job_total, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_usb_processed_events_total, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_usb_processed_irq_events_total, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_usb_processed_injected_events_total, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_usb_batches_total, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_next_target_ap, 1, __ATOMIC_RELAXED);
    for (uint64_t i = 0; i < kMaxCpus; i++) {
        __atomic_store_n(&g_usb_ap_deferred_job_by_cpu[i], 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_usb_head_by_cpu[i], 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_usb_tail_by_cpu[i], 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_usb_queue_high_water_by_cpu[i], 0, __ATOMIC_RELAXED);
    }
    log_info("usb: host IRQ queue + AP deferred processing ready.");
    if (!pmm_ready() || !vmm_ready()) {
        log_warn("xhci: unavailable because memory subsystem is not ready.");
        return true;
    }
    diagnostic_stage("PCI scan");
    if (!scan_xhci_controller()) {
        log_warn("xhci: no PCI class 0C/03/30 controller found.");
        return true;
    }
    for (uint32_t i = 0; i < g_xhci_controller_count; i++) {
        xhci_controller &c = g_xhci_controllers[i];
        char bus_hex[19];
        char dev_hex[19];
        char fn_hex[19];
        char vendor_hex[19];
        char device_hex[19];
        kernel_format_hex64(bus_hex, c.bus);
        kernel_format_hex64(dev_hex, c.device);
        kernel_format_hex64(fn_hex, c.function);
        kernel_format_hex64(vendor_hex, c.vendor);
        kernel_format_hex64(device_hex, c.device_id);
        serial_write("xhci: PCI controller bus=");
        serial_write(bus_hex);
        serial_write(" dev=");
        serial_write(dev_hex);
        serial_write(" fn=");
        serial_write(fn_hex);
        serial_write(" vendor=");
        serial_write(vendor_hex);
        serial_write(" device=");
        serial_write(device_hex);
        serial_write("\n");
        diagnostic_stage("mapping BAR");
        if (!configure_bar(&c)) {
            log_warn("xhci: unsupported or invalid MMIO BAR.");
            continue;
        }
        c.initialized = false;
        c.noop_complete = false;
        if (!initialize_xhci_controller(&c)) {
            log_warn("xhci: controller reset/startup failed.");
            continue;
        }
        char cap_hex[19];
        char slots_hex[19];
        char ports_hex[19];
        kernel_format_hex64(cap_hex, c.cap_length);
        kernel_format_hex64(slots_hex, c.hcsparams1 & 0xFFU);
        kernel_format_hex64(ports_hex, (c.hcsparams1 >> 24U) & 0xFFU);
        serial_write("xhci: controller ready cap_length=");
        serial_write(cap_hex);
        serial_write(" slots=");
        serial_write(slots_hex);
        serial_write(" ports=");
        serial_write(ports_hex);
        serial_write("\n");

        const uint64_t start = timer_start();
        bool timed_out_wait = false;
        while (!poll_noop_completion(&c)) {
            if (timed_out(start, kXhciPollTicks)) {
                timed_out_wait = true;
                break;
            }
            cpu_pause();
        }
        if (timed_out_wait) {
            char status_hex[19];
            const uint64_t op = c.mmio_virt + c.cap_length;
            kernel_format_hex64(status_hex, mmio_read32(op + 4U));
            serial_write("xhci: hardware No-Op completion timeout usb_status=");
            serial_write(status_hex);
            serial_write("\n");
        } else if (c.noop_complete) {
            char trb_hex[19];
            kernel_format_hex64(trb_hex, c.command_phys);
            serial_write("xhci: hardware No-Op completion Success trb=");
            serial_write(trb_hex);
            serial_write(" completion_code=1\n");
        }
    }
    return true;
}

bool xhci_noop_completion_ready(void) {
    for (uint32_t i = 0; i < g_xhci_controller_count; i++) {
        if (g_xhci_controllers[i].noop_complete) return true;
    }
    return false;
}

void usb_on_host_irq(void) {
    __atomic_fetch_add(&g_usb_host_irq_total, 1, __ATOMIC_RELAXED);
    uint64_t target_cpu = 0;
    if (!pick_target_ap(&target_cpu) || !enqueue_usb_event(target_cpu, kUsbEventSourceIrq)) {
        __atomic_fetch_add(&g_usb_host_irq_drop_total, 1, __ATOMIC_RELAXED);
    }
}

uint64_t usb_inject_events(uint64_t count) {
    uint64_t injected = 0;
    for (uint64_t i = 0; i < count; i++) {
        __atomic_fetch_add(&g_usb_host_irq_total, 1, __ATOMIC_RELAXED);
        uint64_t target_cpu = 0;
        if (!pick_target_ap(&target_cpu) || !enqueue_usb_event(target_cpu, kUsbEventSourceInject)) {
            __atomic_fetch_add(&g_usb_host_irq_drop_total, 1, __ATOMIC_RELAXED);
            continue;
        }
        injected++;
    }
    return injected;
}

bool usb_poll_ap_processing_trigger(uint64_t cpu_index, uint64_t tick) {
    if (cpu_index == 0 || cpu_index >= kMaxCpus) {
        return false;
    }
    const uint64_t stride = __atomic_load_n(&g_poll_stride_ticks, __ATOMIC_RELAXED);
    if (stride == 0 || (tick % stride) != 0) {
        return false;
    }
    const uint64_t trigger = __atomic_load_n(&g_queue_trigger, __ATOMIC_RELAXED);
    if (trigger == 0 || queue_depth_for_cpu(cpu_index) < trigger) {
        return false;
    }
    return scheduler_enqueue_ap_maintenance_job(cpu_index);
}

bool usb_set_ap_processing_trigger_config(uint64_t poll_stride_ticks, uint64_t queue_trigger) {
    if (poll_stride_ticks == 0 || queue_trigger == 0) {
        return false;
    }
    __atomic_store_n(&g_poll_stride_ticks, poll_stride_ticks, __ATOMIC_RELAXED);
    __atomic_store_n(&g_queue_trigger, queue_trigger, __ATOMIC_RELAXED);
    return true;
}

void usb_process_ap_deferred_job(uint64_t cpu_index, uint64_t sequence) {
    (void)sequence;
    if (cpu_index >= kMaxCpus) {
        return;
    }
    uint64_t processed = 0;
    uint64_t processed_irq = 0;
    uint64_t processed_injected = 0;
    for (uint64_t i = 0; i < kUsbBatchPerApJob; i++) {
        usb_event event = {};
        if (!dequeue_usb_event(cpu_index, &event)) {
            break;
        }
        if (event.source == kUsbEventSourceIrq) {
            processed_irq++;
        } else if (event.source == kUsbEventSourceInject) {
            processed_injected++;
        }
        processed++;
    }
    if (processed == 0) {
        return;
    }
    __atomic_fetch_add(&g_usb_processed_events_total, processed, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_usb_processed_irq_events_total, processed_irq, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_usb_processed_injected_events_total, processed_injected, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_usb_batches_total, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_usb_ap_deferred_job_total, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_usb_ap_deferred_job_by_cpu[cpu_index], 1, __ATOMIC_RELAXED);
}

uint64_t usb_host_irq_total(void) {
    return __atomic_load_n(&g_usb_host_irq_total, __ATOMIC_RELAXED);
}

uint64_t usb_host_irq_drop_total(void) {
    return __atomic_load_n(&g_usb_host_irq_drop_total, __ATOMIC_RELAXED);
}

uint64_t usb_ap_deferred_job_total(void) {
    return __atomic_load_n(&g_usb_ap_deferred_job_total, __ATOMIC_RELAXED);
}

uint64_t usb_ap_deferred_job_for_cpu(uint64_t cpu_index) {
    if (cpu_index >= kMaxCpus) {
        return 0;
    }
    return __atomic_load_n(&g_usb_ap_deferred_job_by_cpu[cpu_index], __ATOMIC_RELAXED);
}

uint64_t usb_processed_events_total(void) {
    return __atomic_load_n(&g_usb_processed_events_total, __ATOMIC_RELAXED);
}

uint64_t usb_processed_irq_events_total(void) {
    return __atomic_load_n(&g_usb_processed_irq_events_total, __ATOMIC_RELAXED);
}

uint64_t usb_processed_injected_events_total(void) {
    return __atomic_load_n(&g_usb_processed_injected_events_total, __ATOMIC_RELAXED);
}

uint64_t usb_batches_total(void) {
    return __atomic_load_n(&g_usb_batches_total, __ATOMIC_RELAXED);
}

uint64_t usb_queue_depth_for_cpu(uint64_t cpu_index) {
    if (cpu_index >= kMaxCpus) {
        return 0;
    }
    return static_cast<uint64_t>(queue_depth_for_cpu(cpu_index));
}

uint64_t usb_queue_high_water_for_cpu(uint64_t cpu_index) {
    if (cpu_index >= kMaxCpus) {
        return 0;
    }
    return __atomic_load_n(&g_usb_queue_high_water_by_cpu[cpu_index], __ATOMIC_RELAXED);
}

uint64_t usb_queue_high_water_total(void) {
    const uint64_t total = smp_total_cpu_count();
    const uint64_t limit = (total < kMaxCpus) ? total : kMaxCpus;
    uint64_t high_water = 0;
    for (uint64_t cpu = 1; cpu < limit; cpu++) {
        high_water += __atomic_load_n(&g_usb_queue_high_water_by_cpu[cpu], __ATOMIC_RELAXED);
    }
    return high_water;
}
