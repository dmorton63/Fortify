#include "fortify/systems/video/renderer.h"

#include <cassert>
#include <cstdio>

void log_info(const char *) {}

int main() {
    assert(renderer_init());
    assert(renderer_ready());
    assert(renderer_active_backend() == renderer_backend::software);

    uint32_t source[4 * 4] = {};
    uint32_t destination[4 * 4] = {};
    for (uint64_t i = 0; i < 16; i++) source[i] = 0x11223344U;
    assert(renderer_fill_rect(destination, 4, 4, 16, 1, 1, 2, 2, 0x55667788U) == 4);
    assert(destination[5] == 0x55667788U);
    assert(destination[0] == 0);
    assert(renderer_blit(destination, 4, 4, 16, source, 4, 4, 16, 4, 4) == 16);
    assert(destination[0] == 0x11223344U);
    assert(destination[15] == 0x11223344U);
    assert(renderer_fill_operations() == 1);
    assert(renderer_blit_operations() == 1);
    assert(renderer_pixels_processed() == 20);
    std::puts("PASS: renderer software fill/blit backend and counters");
}
