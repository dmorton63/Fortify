#include "fortify/systems/process/process.h"
#include "fortify/systems/boot/boot.h"
#include "fortify/systems/logging/log.h"
#include "fortify/systems/scheduler/scheduler.h"
namespace {
constexpr uint64_t kMaxProcesses = 64;

struct process_slot {
    bool used;
    process_info info;
    char name[32];
};

process_slot g_processes[kMaxProcesses];
uint64_t g_next_pid = 1;
uint64_t g_spawn_total = 0;
uint64_t g_exit_total = 0;
uint64_t g_current_pid_by_cpu[64] = {};

uint64_t find_slot_for_pid(uint64_t pid) {
    for (uint64_t i = 0; i < kMaxProcesses; i++) {
        if (g_processes[i].used && g_processes[i].info.pid == pid) return i;
    }
    return kMaxProcesses;
}

uint64_t copy_name(const char *name, char *out, uint64_t out_size) {
    if (name == 0 || out == 0 || out_size == 0) return 0;
    uint64_t length = 0;
    while (name[length] != '\0' && length + 1 < out_size) {
        out[length] = name[length];
        length++;
    }
    out[length] = '\0';
    return length;
}
}

bool process_init(void) {
    for (uint64_t i = 0; i < kMaxProcesses; i++) {
        g_processes[i].used = false;
        g_processes[i].info = {0, process_state::unused, 0, 0, 0, 0};
        g_processes[i].name[0] = '\0';
    }
    for (uint64_t i = 0; i < 64; i++) g_current_pid_by_cpu[i] = 0;
    g_next_pid = 1;
    g_spawn_total = 0;
    g_exit_total = 0;
    process_spawn("kernel", 0);
    log_info("process: ABI/process table initialized.");
    return true;
}

uint64_t process_spawn(const char *name, uint64_t cpu_index) {
    for (uint64_t i = 0; i < kMaxProcesses; i++) {
        if (g_processes[i].used) continue;
        const uint64_t pid = g_next_pid++;
        g_processes[i].used = true;
        g_processes[i].info.pid = pid;
        g_processes[i].info.state = process_state::ready;
        g_processes[i].info.cpu_index = cpu_index;
        g_processes[i].info.parent_pid = process_current_pid();
        g_processes[i].info.exit_status = 0;
        g_processes[i].info.ticks = 0;
        copy_name(name, g_processes[i].name, sizeof(g_processes[i].name));
        g_spawn_total++;
        if (cpu_index < 64 && g_current_pid_by_cpu[cpu_index] == 0) {
            g_current_pid_by_cpu[cpu_index] = pid;
        }
        return pid;
    }
    return 0;
}

bool process_exit(uint64_t pid, uint64_t status) {
    const uint64_t slot = find_slot_for_pid(pid);
    if (slot >= kMaxProcesses) return false;
    g_processes[slot].info.state = process_state::zombie;
    g_processes[slot].info.exit_status = status;
    g_exit_total++;
    const uint64_t cpu = g_processes[slot].info.cpu_index;
    if (cpu < 64 && g_current_pid_by_cpu[cpu] == pid) {
        g_current_pid_by_cpu[cpu] = 0;
    }
    return true;
}

bool process_wait(uint64_t pid, uint64_t *out_status) {
    const uint64_t slot = find_slot_for_pid(pid);
    if (slot >= kMaxProcesses || g_processes[slot].info.state != process_state::zombie) {
        return false;
    }
    if (out_status != 0) *out_status = g_processes[slot].info.exit_status;
    g_processes[slot].used = false;
    g_processes[slot].info = {0, process_state::unused, 0, 0, 0, 0};
    g_processes[slot].name[0] = '\0';
    return true;
}

bool process_kill(uint64_t pid) {
    return pid != 0 && process_exit(pid, 128);
}

extern "C" uint64_t process_syscall_getpid(void) {
    return process_current_pid();
}

uint64_t process_current_pid(void) {
    const uint64_t cpu = boot_current_cpu_index();
    if (cpu < 64) return g_current_pid_by_cpu[cpu];
    return 0;
}

uint64_t process_count(void) {
    uint64_t count = 0;
    for (uint64_t i = 0; i < kMaxProcesses; i++)
        if (g_processes[i].used) count++;
    return count;
}

uint64_t process_spawn_total(void) { return g_spawn_total; }
uint64_t process_exit_total(void) { return g_exit_total; }

bool process_get_info(uint64_t pid, process_info *out_info) {
    if (out_info == 0) return false;
    const uint64_t slot = find_slot_for_pid(pid);
    if (slot >= kMaxProcesses) return false;
    *out_info = g_processes[slot].info;
    return true;
}

uint64_t process_syscall(interrupt_frame *frame) {
    if (frame == 0) return 0;
    switch (frame->rax) {
        case kProcessSyscallGetPid:
            frame->rax = process_current_pid();
            break;
        case kProcessSyscallSpawn:
            frame->rax = process_spawn("syscall", frame->rbx);
            break;
        case kProcessSyscallExit:
            frame->rax = process_exit(process_current_pid(), frame->rbx) ? 0 : UINT64_MAX;
            break;
        case kProcessSyscallWait:
            {
                uint64_t status = 0;
                frame->rax = process_wait(frame->rbx, &status) ? status : UINT64_MAX;
            }
            break;
        case kProcessSyscallYield:
            scheduler_yield();
            frame->rax = 0;
            break;
        case kProcessSyscallKill:
            frame->rax = process_kill(frame->rbx) ? 0 : UINT64_MAX;
            break;
        default:
            frame->rax = UINT64_MAX;
            break;
    }
    return frame->rax;
}
