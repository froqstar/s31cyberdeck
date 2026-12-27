#pragma once

#include <stdbool.h>
#include <stdint.h>

/* SSH session manager: one lazily-connected libssh session per configured
 * host, tmux channels per UI tab. All operations are async: commands queue
 * per host, results arrive as events drained by the UI task. See ../UI.md. */

typedef enum {
    SSHM_CONNECTED, /* host session up (initial or after reconnect) */
    SSHM_LOST,      /* host session dropped; auto-reconnect in progress */
    SSHM_FAILED,    /* tab<0: connect/list/kill failed; tab>=0: exec failed */
    SSHM_SESSIONS,  /* `tmux ls` results for `host` */
    SSHM_DATA,      /* terminal output for (host, tab) */
    SSHM_EOF,       /* remote closed (host, tab) */
    SSHM_TAB_OPEN,  /* exec accepted for (host, tab) */
    SSHM_KILLED,    /* `tmux kill-session` done; name in sessions[0] */
} sshm_ev_type_t;

#define SSHM_SESS_MAX 8
#define SSHM_SESS_LEN 24
#define SSHM_DATA_MAX 4096

typedef struct {
    sshm_ev_type_t type;
    int host;
    int tab; /* stable UI tab id, or -1 for host-level events */
    char sessions[SSHM_SESS_MAX][SSHM_SESS_LEN];
    int n_sessions;
    uint8_t data[SSHM_DATA_MAX];
    int data_len;
    int err; /* libssh status or 0 */
} sshm_ev_t;

#define SSH_HOST_NAME_MAX 64
#define SSH_HOST_ADDR_MAX 24
#define SSH_HOST_USER_MAX 64
#define SSHM_MAX_HOSTS 8 /* runtime host-list cap; ml.c fills up to this many.
                          * ~70 KB PSRAM per slot (pend/list/queue) + 64 KB task
                          * stack while connected; 8 covers a whole tailnet. */

/* One SSH host. Filled at runtime from the tailnet peer table (ml.c ->
 * sshm_set_hosts). The deck authenticates with its on-device key, so there
 * is no per-host password/keypath. */
typedef struct {
    char name[SSH_HOST_NAME_MAX]; /* tailnet hostname (display) */
    char addr[SSH_HOST_ADDR_MAX]; /* tailnet (VPN) IP */
    int port;
    char user[SSH_HOST_USER_MAX]; /* CONFIG_CYBERDECK_SSH_USER */
} ssh_host_t;

int sshm_host_count(void);

/* Thread-safe snapshot copy of one host (false if idx invalid). Use whenever
 * the entry may be replaced concurrently (sshm_set_hosts runs from the
 * microlink task). */
bool sshm_host_copy(int idx, ssh_host_t *out);

/* Replace the host list (called from ml.c as tailnet peers change).
 * n is clamped to SSHM_MAX_HOSTS; entries are copied. */
void sshm_set_hosts(const ssh_host_t *hosts, int n);

void sshm_init(void);

/* Drain one event (timeout_ms < 0 = block). Returns true if one arrived. */
bool sshm_next_event(sshm_ev_t *ev, int timeout_ms);

/* Queue per-host commands. All safe to call from any task. */
void sshm_list_sessions(int host);
/* Kill one tmux session (exact name): `tmux kill-session -t '=NAME'` on a
 * transient channel. Result: SSHM_KILLED (name in ev.sessions[0]) or
 * SSHM_FAILED err -10. */
void sshm_kill_session(int host, const char *session);
bool sshm_open_tab(int host, int tab, const char *session, int cols, int rows,
                   bool tmux);
void sshm_close_tab(int host, int tab);
void sshm_send_input(int host, int tab, const uint8_t *data, int len);
void sshm_resize_tab(int host, int tab, int cols, int rows);