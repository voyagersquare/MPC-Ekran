#ifndef MPC_EKRAN_SERVER_H
#define MPC_EKRAN_SERVER_H

/* Starts the HTTP/stream/control server in a dedicated low-priority background thread. */
int ekran_server_start(int port);

/* Runs the HTTP/stream/control server in the current thread (blocking, for standalone mode). */
int ekran_server_run(int port);

/* Stops the running server cleanly. */
void ekran_server_stop(void);

#endif
