#include <cassert>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>
#include "fortify/systems/boot/boot.h"
#include "fortify/systems/subsystems/subsystems.h"

namespace hardware {
struct byte { uint8_t value; uint8_t flags; };
std::deque<byte> output;
std::vector<uint8_t> mouse_commands;
uint8_t config = 0x45;
uint8_t slave = 0xB3;
uint8_t master = 0xD8;
uint8_t next_write = 0;
bool acknowledge = true;
bool resend = false;
bool busy = false;
uint64_t irq_flags = 0x202;
uint64_t restored_flags = 0;
bool irq_locked = false;
void reset() {
    output.clear();
    mouse_commands.clear();
    config = 0x45;
    slave = 0xB3;
    master = 0xD8;
    next_write = 0;
    acknowledge = true;
    resend = busy = false;
    irq_flags = 0x202;
    restored_flags = 0;
    irq_locked = false;
}
void push(uint8_t value, uint8_t flags = 0x20) { output.push_back({value, flags}); }
} // namespace hardware

extern "C" uint8_t fortify_mouse_test_inb(uint16_t port) {
    using namespace hardware;
    if (port == 0x64)
        return static_cast<uint8_t>((busy ? 2 : 0) |
            (output.empty() ? 0 : (1 | output.front().flags)));
    if (port == 0x60) {
        assert(!output.empty());
        const uint8_t value = output.front().value;
        output.pop_front();
        return value;
    }
    if (port == 0xA1) return slave;
    if (port == 0x21) return master;
    assert(false);
    return 0;
}

extern "C" void fortify_mouse_test_outb(uint16_t port, uint8_t value) {
    using namespace hardware;
    if (port == 0xA1) { slave = value; return; }
    if (port == 0x21) { master = value; return; }
    if (port == 0x64) {
        switch (value) {
            case 0xAD: config |= 0x10; return;
            case 0xA7: config |= 0x20; return;
            case 0xAE: config &= static_cast<uint8_t>(~0x10); return;
            case 0xA8: config &= static_cast<uint8_t>(~0x20); return;
            case 0x20: push(config, 0); return;
            case 0x60: next_write = 1; return;
            case 0xD4: next_write = 2; return;
            default: assert(false);
        }
    }
    assert(port == 0x60);
    if (next_write == 1) config = value;
    else if (next_write == 2) {
        mouse_commands.push_back(value);
        if (acknowledge) {
            push(resend ? 0xFE : 0xFA);
            resend = false;
        }
    } else assert(false);
    next_write = 0;
}

extern "C" uint64_t fortify_mouse_test_lock_irqs() {
    assert(!hardware::irq_locked);
    hardware::irq_locked = true;
    return hardware::irq_flags;
}
extern "C" void fortify_mouse_test_restore_irqs(uint64_t flags) {
    assert(hardware::irq_locked);
    hardware::irq_locked = false;
    hardware::restored_flags = flags;
}

static limine_framebuffer_response test_response;
limine_framebuffer_response *boot_framebuffer_response() { return &test_response; }
limine_hhdm_response *boot_hhdm_response() { return nullptr; }
uint64_t timer_ticks() { return 1000; }
#include "../src/systems/video/video.cpp"

static void feed(uint8_t byte, uint8_t flags = 0x20) {
    hardware::push(byte, flags);
    input_on_mouse_irq();
}
static void packet(int dx, int dy, uint8_t buttons) {
    assert(dx >= -127 && dx <= 127 && dy >= -127 && dy <= 127);
    const int ps2_y = -dy;
    const uint8_t header = static_cast<uint8_t>(0x08 | buttons |
        (dx < 0 ? 0x10 : 0) | (ps2_y < 0 ? 0x20 : 0));
    feed(header);
    feed(static_cast<uint8_t>(dx));
    feed(static_cast<uint8_t>(ps2_y));
}
static void initialize() {
    hardware::reset();
    assert(input_mouse_init());
    assert(input_mouse_available());
    assert(!hardware::irq_locked);
    assert(hardware::restored_flags == hardware::irq_flags);
    assert((hardware::config & 0x73) == 0x43); // Translation kept, clocks/IRQs on.
    assert(hardware::slave == static_cast<uint8_t>(0xB3 & ~0x10));
    assert(hardware::master == static_cast<uint8_t>(0xD8 & ~0x04));
    assert((hardware::mouse_commands == std::vector<uint8_t>{0xF6, 0xF4}));
}

int main() {
    initialize();
    mouse_message message = {};
    assert(!input_read_mouse_message(nullptr));
    assert(!input_read_mouse_message(&message));
    feed(0); // Bad packet start.
    packet(10, -7, 0);
    assert(input_read_mouse_message(&message));
    assert(message.delta_x == 10 && message.delta_y == -7 && message.buttons == 0);
    packet(-1, 3, 3);
    assert(input_read_mouse_message(&message));
    assert(message.delta_x == -1 && message.delta_y == 3 && message.buttons == 3);
    feed(0xC9); feed(0xFF); feed(0xFF);
    assert(input_read_mouse_message(&message));
    assert(message.delta_x == 0 && message.delta_y == 0 && message.buttons == 1);
    feed(0x08); feed(0x12, 0x60); // Parity error clears partial packet.
    packet(4, 5, 0);
    assert(input_read_mouse_message(&message));
    assert(message.delta_x == 4 && message.delta_y == 5);
    hardware::push(0x1E, 0); // A keyboard scancode must remain untouched.
    input_on_mouse_irq();
    assert(hardware::output.size() == 1 && hardware::output.front().value == 0x1E);
    hardware::output.clear();
    std::puts("PASS mouse packets: sync, signed motion, Y inversion, buttons, overflow, parity, keyboard isolation");

    initialize();
    for (int i = 0; i < 200; i++) packet(1, 0, 1);
    packet(0, 0, 0); // Release is dropped by a full queue, then recovered.
    assert(input_mouse_drop_total() > 0);
    int pressed = 0, released = 0;
    while (input_read_mouse_message(&message)) {
        if (message.buttons == 1) pressed++;
        if (message.buttons == 0) released++;
    }
    assert(pressed == 127 && released == 1);
    assert(!input_read_mouse_message(&message));
    packet(0, 0, 1);
    assert(input_read_mouse_message(&message) && message.buttons == 1);
    assert(!input_read_mouse_message(&message));
    std::puts("PASS mouse queue: bounded overflow and final-button recovery");

    hardware::reset();
    hardware::resend = true;
    hardware::irq_flags = 2; // Entry with IF clear must remain so.
    assert(input_mouse_init());
    assert(hardware::restored_flags == 2);
    assert((hardware::mouse_commands == std::vector<uint8_t>{0xF6, 0xF6, 0xF4}));
    hardware::reset();
    hardware::acknowledge = false;
    assert(!input_mouse_init());
    assert(!input_mouse_available());
    assert((hardware::slave & 0x10) != 0);
    assert((hardware::config & 0x53) == 0x41); // Keyboard IRQ/clock and translation.
    assert(!hardware::irq_locked);
    hardware::reset();
    hardware::busy = true;
    assert(!input_mouse_init());
    assert(!hardware::irq_locked && !input_mouse_available());
    std::puts("PASS initialization: ACK/resend, IF preservation, missing device and busy-controller bounded failure");

    initialize();
    std::vector<uint32_t> pixels(1280 * 720);
    limine_framebuffer fb = {pixels.data(), 1280, 720, 1280 * 4, 32,
                            LIMINE_FRAMEBUFFER_RGB, 8, 16, 8, 8, 8, 0};
    limine_framebuffer *frames[] = {&fb};
    test_response = {1, frames};
    assert(video_init() && compositor_init());
    assert(video_set_input_surface_draft("keep-this-draft"));
    const auto *button = find_surface_by_shell_region(surface_shell_region::taskbar_terminal);
    const int target_x = button->x + 12;
    const int target_y = button->y + 12;
    while (g_pointer_x != target_x || g_pointer_y != target_y) {
        int dx = target_x - g_pointer_x, dy = target_y - g_pointer_y;
        if (dx > 127) dx = 127;
        if (dx < -127) dx = -127;
        if (dy > 127) dy = 127;
        if (dy < -127) dy = -127;
        packet(-dx, -dy, 0);
        input_dispatch_mouse_events();
    }
    assert(g_pointer_visible);
    packet(0, 0, 1);
    input_dispatch_mouse_events();
    auto *terminal = find_surface_by_id(g_command_center_surface_id);
    assert(terminal->info.state == surface_state::collapsed);
    packet(0, 0, 1);
    input_dispatch_mouse_events();
    assert(terminal->info.state == surface_state::collapsed);
    packet(0, 0, 0);
    packet(0, 0, 1);
    packet(0, 0, 0);
    input_dispatch_mouse_events();
    assert(terminal->info.state == surface_state::floating);
    assert(g_focused_surface_id == g_input_surface_id);
    assert(std::string(g_input_surface_draft) == "keep-this-draft");
    draw_panel(1000);
    std::puts("PASS integration: emulated PS/2 port bytes -> IRQ parser -> queue -> runtime drain -> Terminal toggle");
}
