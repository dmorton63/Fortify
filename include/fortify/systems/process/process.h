#ifndef FORTIFY_PROCESS_H
#define FORTIFY_PROCESS_H

#include "fortify/systems/interrupts/interrupts.h"

#include <stdbool.h>
#include <stdint.h>

enum class process_state : uint8_t {
    unused = 0,
    ready = 1,
    running = 2,
    blocked = 3,
    zombie = 4,
};

struct process_info {
    uint64_t pid;
    process_state state;
    uint64_t cpu_index;
    uint64_t parent_pid;
    uint64_t exit_status;
    uint64_t ticks;
};

constexpr uint64_t kProcessSyscallGetPid = 1;
constexpr uint64_t kProcessSyscallSpawn = 2;
constexpr uint64_t kProcessSyscallExit = 3;
constexpr uint64_t kProcessSyscallWait = 4;
constexpr uint64_t kProcessSyscallYield = 5;
constexpr uint64_t kProcessSyscallKill = 6;

bool process_init(void);
uint64_t process_spawn(const char *name, uint64_t cpu_index);
bool process_exit(uint64_t pid, uint64_t status);
bool process_wait(uint64_t pid, uint64_t *out_status);
bool process_kill(uint64_t pid);
uint64_t process_current_pid(void);
uint64_t process_count(void);
uint64_t process_spawn_total(void);
uint64_t process_exit_total(void);
bool process_get_info(uint64_t pid, process_info *out_info);
uint64_t process_syscall(interrupt_frame *frame);
extern "C" uint64_t process_syscall_getpid(void);

#endif
