#include "fortify/systems/process/process.h"

#include <cassert>
#include <cstdio>

uint64_t boot_current_cpu_index(void) { return 0; }
void log_info(const char *) {}
bool scheduler_yield(void) { return true; }

int main() {
    static_assert(sizeof(ring3_interrupt_frame) == 176);
    static_assert(offsetof(ring3_interrupt_frame, rsp) == 160);
    static_assert(offsetof(ring3_interrupt_frame, ss) == 168);

    assert(process_init());
    assert(process_count() == 1);
    assert(process_current_pid() == 1);
    assert(process_syscall_getpid() == 1);

    const uint64_t pid = process_spawn("worker", 0);
    assert(pid == 2);
    assert(process_count() == 2);
    process_info info = {};
    assert(process_get_info(pid, &info));
    assert(info.pid == pid && info.state == process_state::ready);

    interrupt_frame frame = {};
    frame.rax = kProcessSyscallGetPid;
    assert(process_syscall(&frame) == 1);
    frame.rax = kProcessSyscallSpawn;
    frame.rbx = 0;
    assert(process_syscall(&frame) == 3);
    frame.rax = kProcessSyscallExit;
    frame.rbx = 7;
    assert(process_syscall(&frame) == 0);

    assert(process_exit(pid, 42));
    uint64_t status = 0;
    assert(process_wait(pid, &status));
    assert(status == 42);
    assert(process_wait(pid, &status) == false);
    assert(process_spawn_total() == 3);
    assert(process_exit_total() == 2);

    std::puts("PASS: process table, spawn/exit/wait, and syscall ABI");
}
