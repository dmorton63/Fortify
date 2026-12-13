#include "fortify/systems/logging/log.h"
#include "fortify/systems/subsystems/subsystems.h"

namespace {
bool g_tpm_ready = false;
bool g_secureboot_ready = false;
}

bool tpm_init(void) {
    g_tpm_ready = false;
    log_info("tpm: TPM discovery/auth stub ready.");
    return true;
}

bool secureboot_init(void) {
    g_secureboot_ready = true;
    log_info("secureboot: chain-of-trust policy stub ready.");
    return true;
}

bool security_status_get(security_status *out_status) {
    if (out_status == 0) return false;
    out_status->tpm = g_tpm_ready;
    out_status->secure_boot = g_secureboot_ready;
    out_status->network = networking_ready();
    if (g_tpm_ready && g_secureboot_ready && out_status->network) {
        out_status->overall_health = 2;
    } else if (g_secureboot_ready && out_status->network) {
        out_status->overall_health = 1;
    } else {
        out_status->overall_health = 0;
    }
    return true;
}

