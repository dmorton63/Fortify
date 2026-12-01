#include "fortify/systems/boot/boot.h"
#include "fortify/systems/console/console.h"
#include "fortify/systems/logging/log.h"
#include "fortify/systems/serial/serial.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

namespace {
uint8_t uart_status = 0x20;
uint64_t status_reads = 0;
std::string transmitted;
std::string displayed;
constexpr uint32_t kGuard = 0x12345678;
constexpr uint64_t kWidth = 96;
constexpr uint64_t kHeight = 48;
constexpr uint64_t kStride = kWidth + 4;
std::vector<uint32_t> pixels(kStride * kHeight + 2, kGuard);
limine_framebuffer framebuffer = {};
limine_framebuffer *framebuffers[] = {&framebuffer};
limine_framebuffer_response response = {};

void reset_output(uint8_t status) {
    uart_status = status;
    status_reads = 0;
    serial_init();
    transmitted.clear();
    displayed.clear();
    std::fill(pixels.begin(), pixels.end(), kGuard);
    assert(console_init());
}

void check_guards() {
    assert(pixels.front() == kGuard && pixels.back() == kGuard);
    for (uint64_t y = 0; y < kHeight; y++)
        for (uint64_t x = kWidth; x < kStride; x++)
            assert(pixels[1 + y * kStride + x] == kGuard);
}
}

uint64_t boot_current_cpu_index(void) { return 0; }
limine_framebuffer_response *boot_framebuffer_response(void) { return &response; }
limine_hhdm_response *boot_hhdm_response(void) { return nullptr; }
bool video_append_command_center_output(const char *text) {
    displayed += text;
    return true;
}

extern "C" uint8_t fortify_serial_test_inb(uint16_t port) {
    assert(port == 0x3FD);
    status_reads++;
    return uart_status;
}

extern "C" void fortify_serial_test_outb(uint16_t port, uint8_t value) {
    if (port == 0x3F8) transmitted += static_cast<char>(value);
}

int main() {
    framebuffer.address = pixels.data() + 1;
    framebuffer.width = kWidth;
    framebuffer.height = kHeight;
    framebuffer.pitch = kStride * 4;
    framebuffer.bpp = 32;
    framebuffer.memory_model = LIMINE_FRAMEBUFFER_RGB;
    framebuffer.red_mask_size = framebuffer.green_mask_size = framebuffer.blue_mask_size = 8;
    framebuffer.red_mask_shift = 16;
    framebuffer.green_mask_shift = 8;
    framebuffer.blue_mask_shift = 0;
    response.framebuffer_count = 1;
    response.framebuffers = framebuffers;

    reset_output(0x20);
    log_info("ready");
    assert(transmitted == "[INFO] ready\r\n");
    assert(displayed == "[INFO] ready\n");

#if FORTIFY_BOOT_DIAGNOSTICS
    for (uint8_t status : {0x00, 0xFF}) {
        reset_output(status);
        serial_write("stage\n");
        assert(status_reads > 0 && status_reads <= 100000);
        assert(transmitted.empty());
        assert(displayed == "stage\n[WARN] COM1 unavailable or timed out; using screen only.\n");
        const uint64_t reads_after_timeout = status_reads;
        serial_write("next\n");
        assert(status_reads == reads_after_timeout);
        assert(displayed.find("next\n") != std::string::npos);
        assert(std::any_of(pixels.begin(), pixels.end(),
                           [](uint32_t pixel) { return pixel != kGuard; }));
        check_guards();
    }

    reset_output(0x20);
    console_write("C\n");
    std::vector<uint32_t> reference(pixels.begin() + 1, pixels.begin() + 1 + kStride * 14);
    reset_output(0x20);
    console_write("A\nB\nC\nD\n");
    for (uint64_t y = 0; y < 14; y++)
        for (uint64_t x = 0; x < 10; x++)
            assert(pixels[1 + y * kStride + x] == reference[y * kStride + x]);
    check_guards();
    std::puts("PASS: UART timeout/absence, continued screen output, single log mirror, framebuffer scroll guards");
#else
    displayed.clear();
    serial_write("raw\n");
    assert(displayed.empty());
    check_guards();
    std::puts("PASS: normal logging preserved; raw serial output is not mirrored");
#endif
}
