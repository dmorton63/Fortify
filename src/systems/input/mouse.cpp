#include "fortify/systems/subsystems/subsystems.h"
#include "fortify/systems/serial/serial.h"

// Standard i8042 auxiliary-port / three-byte PS/2 mouse for the current
// legacy-PIC QEMU target. This is not a USB HID driver.
namespace {
constexpr uint16_t kData = 0x60;
constexpr uint16_t kStatusCommand = 0x64;
constexpr uint32_t kPollLimit = 100000;
constexpr uint32_t kQueueSize = 128;
struct queued_mouse_message {
    mouse_message message;
    uint64_t sequence;
};
queued_mouse_message g_mouse_queue[kQueueSize] = {};
uint32_t g_mouse_head = 0;
uint32_t g_mouse_tail = 0;
uint64_t g_mouse_drops = 0;
bool g_mouse_ready = false;
bool g_mouse_first_packet_logged = false;
uint8_t g_mouse_packet[3] = {};
uint8_t g_mouse_packet_length = 0;
uint8_t g_mouse_delivered_buttons = 0;
uint64_t g_mouse_sequence = 0;
uint64_t g_mouse_packet_total = 0;
uint64_t g_mouse_latest_state = 0; // sequence << 8 | buttons
uint64_t g_mouse_delivered_sequence = 0;

#ifdef FORTIFY_MOUSE_HOST_TEST
// Host-test seams never run privileged instructions.
extern "C" uint8_t fortify_mouse_test_inb(uint16_t);
extern "C" void fortify_mouse_test_outb(uint16_t, uint8_t);
extern "C" uint64_t fortify_mouse_test_lock_irqs(void);
extern "C" void fortify_mouse_test_restore_irqs(uint64_t);
uint8_t mouse_inb(uint16_t port) { return fortify_mouse_test_inb(port); }
void mouse_outb(uint16_t port, uint8_t value) { fortify_mouse_test_outb(port, value); }
uint64_t lock_irqs() { return fortify_mouse_test_lock_irqs(); }
void restore_irqs(uint64_t flags) { fortify_mouse_test_restore_irqs(flags); }
#else
uint8_t mouse_inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
void mouse_outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}
uint64_t lock_irqs() {
    uint64_t flags;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}
void restore_irqs(uint64_t flags) {
    if ((flags & (1ULL << 9)) != 0) __asm__ volatile ("sti" : : : "memory");
}
#endif

bool write_port(uint16_t port, uint8_t value) {
    for (uint32_t i = 0; i < kPollLimit; i++) {
        if ((mouse_inb(kStatusCommand) & 0x02U) == 0) {
            mouse_outb(port, value);
            return true;
        }
        __asm__ volatile ("pause");
    }
    return false;
}

bool read_byte(bool auxiliary, uint8_t *value) {
    for (uint32_t i = 0; i < kPollLimit; i++) {
        const uint8_t status = mouse_inb(kStatusCommand);
        if ((status & 1U) == 0) {
            __asm__ volatile ("pause");
            continue;
        }
        const uint8_t byte = mouse_inb(kData);
        if ((status & 0xC0U) != 0) return false;
        if (((status & 0x20U) != 0) == auxiliary) {
            *value = byte;
            return true;
        }
        // Both device clocks are disabled while configuring the controller.
        // Any mismatched byte here is stale startup data, not a live event.
    }
    return false;
}

bool set_config(uint8_t value) {
    return write_port(kStatusCommand, 0x60) && write_port(kData, value);
}

bool send_mouse_command(uint8_t command) {
    for (uint32_t retry = 0; retry < 3; retry++) {
        uint8_t reply = 0;
        if (!write_port(kStatusCommand, 0xD4) || !write_port(kData, command) ||
            !read_byte(true, &reply)) return false;
        if (reply == 0xFA) return true;
        if (reply != 0xFE) return false; // Resend only when explicitly requested.
    }
    return false;
}

void enqueue_packet() {
    __atomic_fetch_add(&g_mouse_packet_total, 1, __ATOMIC_RELAXED);
    mouse_message message = {};
    message.buttons = g_mouse_packet[0] & 7U;
    // An overflowing motion packet still carries valid button state.
    if ((g_mouse_packet[0] & 0xC0U) == 0) {
        message.delta_x = static_cast<int16_t>(g_mouse_packet[1]) -
                          ((g_mouse_packet[0] & 0x10U) != 0 ? 256 : 0);
        const int16_t up = static_cast<int16_t>(g_mouse_packet[2]) -
                           ((g_mouse_packet[0] & 0x20U) != 0 ? 256 : 0);
        message.delta_y = static_cast<int16_t>(-up);
    }
    const uint64_t sequence = ++g_mouse_sequence;
    const uint32_t tail = __atomic_load_n(&g_mouse_tail, __ATOMIC_RELAXED);
    const uint32_t next = (tail + 1) % kQueueSize;
    if (next == __atomic_load_n(&g_mouse_head, __ATOMIC_ACQUIRE)) {
        __atomic_fetch_add(&g_mouse_drops, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&g_mouse_latest_state, (sequence << 8) | message.buttons, __ATOMIC_RELEASE);
        return;
    }
    g_mouse_queue[tail] = {message, sequence};
    __atomic_store_n(&g_mouse_tail, next, __ATOMIC_RELEASE);
    __atomic_store_n(&g_mouse_latest_state, (sequence << 8) | message.buttons, __ATOMIC_RELEASE);
}
} // namespace

bool input_mouse_init(void) {
    const uint64_t flags = lock_irqs();
    __atomic_store_n(&g_mouse_ready, false, __ATOMIC_RELEASE);
    g_mouse_head = g_mouse_tail = 0;
    g_mouse_drops = 0;
    g_mouse_packet_length = 0;
    g_mouse_delivered_buttons = 0;
    g_mouse_sequence = g_mouse_latest_state = g_mouse_delivered_sequence = 0;
    g_mouse_packet_total = 0;
    const uint8_t slave_mask = mouse_inb(0xA1);
    uint8_t config = 0;
    bool have_config = false;
    bool ok = write_port(kStatusCommand, 0xAD) && write_port(kStatusCommand, 0xA7);
    // Discard bounded stale firmware/startup bytes, before issuing commands.
    for (uint32_t i = 0; ok && i < 32 && (mouse_inb(kStatusCommand) & 1U) != 0; i++)
        (void)mouse_inb(kData);
    if (ok && write_port(kStatusCommand, 0x20) && read_byte(false, &config)) {
        have_config = true;
        // Preserve translation/system bits; temporarily keep both IRQs off.
        ok = set_config(static_cast<uint8_t>(config & ~0x03U)) &&
             write_port(kStatusCommand, 0xA8) &&
             send_mouse_command(0xF6) && send_mouse_command(0xF4);
    } else {
        ok = false;
    }
    if (ok) {
        // Enable both clocks and IRQs without disturbing keyboard translation.
        ok = set_config(static_cast<uint8_t>((config | 0x03U) & ~0x30U)) &&
             write_port(kStatusCommand, 0xAE);
    }
    if (ok) {
        __atomic_store_n(&g_mouse_ready, true, __ATOMIC_RELEASE);
        mouse_outb(0xA1, static_cast<uint8_t>(slave_mask & ~0x10U));
        mouse_outb(0x21, static_cast<uint8_t>(mouse_inb(0x21) & ~0x04U));
    } else {
        // Never unmask IRQ12 after a failed handshake. Restore keyboard service
        // on a best-effort, bounded path even when no auxiliary device exists.
        if (have_config)
            (void)set_config(static_cast<uint8_t>((config | 0x21U) & ~0x12U));
        (void)write_port(kStatusCommand, 0xA7);
        (void)write_port(kStatusCommand, 0xAE);
        mouse_outb(0xA1, static_cast<uint8_t>(slave_mask | 0x10U));
    }
    restore_irqs(flags);
    return ok;
}

void input_on_mouse_irq(void) {
    const uint8_t status = mouse_inb(kStatusCommand);
    if ((status & 0x21U) != 0x21U) return; // Leave keyboard bytes for IRQ1.
    const uint8_t byte = mouse_inb(kData);
    if (!__atomic_load_n(&g_mouse_ready, __ATOMIC_ACQUIRE) || (status & 0xC0U) != 0) {
        g_mouse_packet_length = 0;
        return;
    }
    if (g_mouse_packet_length == 0 && (byte & 0x08U) == 0) return;
    g_mouse_packet[g_mouse_packet_length++] = byte;
    if (g_mouse_packet_length == 3) {
        g_mouse_packet_length = 0;
        if (!__atomic_exchange_n(&g_mouse_first_packet_logged, true, __ATOMIC_RELAXED)) {
            serial_write("[INFO] input: first PS/2 mouse packet received.\n");
        }
        enqueue_packet();
    }
}

bool input_read_mouse_message(mouse_message *out_message) {
    if (out_message == 0 || !__atomic_load_n(&g_mouse_ready, __ATOMIC_ACQUIRE)) return false;
    for (uint32_t n = 0; n < kQueueSize; n++) {
        const uint32_t head = __atomic_load_n(&g_mouse_head, __ATOMIC_RELAXED);
        if (head != __atomic_load_n(&g_mouse_tail, __ATOMIC_ACQUIRE)) {
            const queued_mouse_message queued = g_mouse_queue[head];
            __atomic_store_n(&g_mouse_head, (head + 1) % kQueueSize, __ATOMIC_RELEASE);
            // A recovery snapshot may have overtaken a concurrently queued
            // packet. Never replay older button edges after that snapshot.
            if (queued.sequence <= g_mouse_delivered_sequence) continue;
            g_mouse_delivered_sequence = queued.sequence;
            *out_message = queued.message;
        } else {
            const uint64_t snapshot = __atomic_load_n(&g_mouse_latest_state, __ATOMIC_ACQUIRE);
            if (head != __atomic_load_n(&g_mouse_tail, __ATOMIC_ACQUIRE)) continue;
            const uint64_t sequence = snapshot >> 8;
            if (sequence <= g_mouse_delivered_sequence) return false;
            g_mouse_delivered_sequence = sequence;
            const uint8_t buttons = snapshot & 7U;
            if (buttons == g_mouse_delivered_buttons) return false;
            // Recover the final button state if overflow dropped a release.
            *out_message = {0, 0, buttons};
        }
        g_mouse_delivered_buttons = out_message->buttons;
        return true;
    }
    return false;
}

void input_dispatch_mouse_events(void) {
    // Only the runtime service calls this consumer, never an interrupt handler.
    mouse_message message = {};
    for (uint32_t i = 0; i < 64 && input_read_mouse_message(&message); i++)
        compositor_route_pointer(message.delta_x, message.delta_y, message.buttons);
}

bool input_mouse_available(void) {
    return __atomic_load_n(&g_mouse_ready, __ATOMIC_ACQUIRE);
}

uint64_t input_mouse_drop_total(void) {
    return __atomic_load_n(&g_mouse_drops, __ATOMIC_RELAXED);
}

uint64_t input_mouse_packet_total(void) {
    return __atomic_load_n(&g_mouse_packet_total, __ATOMIC_RELAXED);
}
