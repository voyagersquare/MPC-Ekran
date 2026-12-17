#define _GNU_SOURCE
#include "server.h"
#include "surface_hook.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int is_mpc_sample_process(void)
{
    const char *dis = getenv("MPC_EKRAN_DISABLE");
    if (dis && dis[0] == '1') return 0;

    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = '\0';
        const char *base = strrchr(exe, '/');
        base = base ? base + 1 : exe;
        if (strcmp(base, "MPC Sample") == 0 || strcmp(base, "MPC") == 0)
            return 1;
    }

    const char *force = getenv("MPC_EKRAN_FORCE");
    if (force && force[0] == '1') return 1;
    return 0;
}

__attribute__((constructor))
static void mpc_ekran_init(void)
{
    if (!is_mpc_sample_process()) return;

    int port = 7420;
    const char *ps = getenv("MPC_EKRAN_PORT");
    if (ps) {
        int v = atoi(ps);
        if (v > 0 && v < 65536) port = v;
    }

    ekran_surface_enable();
    ekran_server_start(port);
}

__attribute__((destructor))
static void mpc_ekran_fini(void)
{
    ekran_server_stop();
}
