#include "fortify/systems/subsystems/subsystems.h"

#include <cassert>
#include <cstdio>

namespace {
bool network_ready_value = false;
}

void log_info(const char *) {}
bool networking_ready(void) { return network_ready_value; }

int main() {
    assert(tpm_init());
    assert(secureboot_init());
    security_status status;
    status.tpm = true;
    status.secure_boot = false;
    status.network = true;
    status.overall_health = 2;
    assert(security_status_get(&status));
    assert(!status.tpm);
    assert(status.secure_boot);
    assert(!status.network);
    assert(status.overall_health == 0);

    network_ready_value = true;
    assert(security_status_get(&status));
    assert(status.tpm == false);
    assert(status.secure_boot);
    assert(status.network);
    assert(status.overall_health == 1);

    std::puts("PASS: security status model and overall health");
}
