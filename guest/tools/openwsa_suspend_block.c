// OpenWSA Clean-Room Open-Source Kernel Suspend Blocker (replaces suspend_block)
// Build: gcc -O2 -static -Wall -Wextra -Werror -s -o openwsa_suspend_block openwsa_suspend_block.c
#define _GNU_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int sig) { (void)sig; g_stop = 1; }

int main(void) {
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);
    const char* lock_name = "openwsa_no_suspend";
    int fd = open("/sys/power/wake_lock", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        (void)!write(fd, lock_name, strlen(lock_name));
        close(fd);
    }
    while (!g_stop) {
        pause();
    }
    return 0;
}
