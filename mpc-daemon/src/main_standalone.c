#define _GNU_SOURCE
#include "server.h"
#include "surface_hook.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

static void on_sig(int sig)
{
    (void)sig;
    ekran_server_stop();
    _exit(0);
}

int main(int argc, char **argv)
{
    int port = 7420;
    if (argc > 1) {
        int v = atoi(argv[1]);
        if (v > 0 && v < 65536) port = v;
    }
    const char *ps = getenv("MPC_EKRAN_PORT");
    if (ps) {
        int v = atoi(ps);
        if (v > 0 && v < 65536) port = v;
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    ekran_surface_enable();
    fprintf(stderr, "mpc-ekran-standalone listening on http://0.0.0.0:%d\n", port);
    return ekran_server_run(port);
}
