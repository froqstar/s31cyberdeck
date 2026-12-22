#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#if defined(__linux__) && !defined(ESP_PLATFORM)
#include <netinet/tcp.h> /* sim only: glibc keeps TCP_KEEP* here */
#endif

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <libssh/libssh.h>

#include "sshmgr.h"
#include "sshkey.h"

/* libssh core export without a public header (channels.h is not installed);
 * ABI: (session, name, ssh_buffer reply, int want_reply) */
extern int ssh_global_request(ssh_session session, const char *request,
                              ssh_buffer buffer, int reply);

static const char *TAG = "sshmgr";

/* PQ-only KEX: never silently fall back to classical key agreement. ML-KEM is
 * preferred; SNTRUP keeps OpenSSH 9.0+ servers reachable. */
static const char *PQ_KEX =
    "mlkem768x25519-sha256,"
    "sntrup761x25519-sha512,"
    "sntrup761x25519-sha512@openssh.com";

static bool pq_kex_selected(const char *name)
{
    if (name == NULL) {
        return false;
    }
    return strcmp(name, "mlkem768x25519-sha256") == 0 ||
           strcmp(name, "sntrup761x25519-sha512") == 0 ||
           strcmp(name, "sntrup761x25519-sha512@openssh.com") == 0;
}

#define MAX_HOSTS SSHM_MAX_HOSTS
#define MAX_CHANS 12
#define CMD_QUEUE_LEN 8
#define EV_QUEUE_LEN 256 /* ~1 MB PSRAM: burst headroom (scrollback ring freed) */
/* libssh known_hosts lookup overflowed at 12 KB (stack protection fault /
 * TLSF corruption). PQ KEX raises the requirement further: libcrux ML-KEM
 * documents ~40 KB stack and SNTRUP761 adds significant usage. Keep 96 KB per
 * host in PSRAM (768 KB max); the tight internal-heap fallback may fail. */
#define TASK_STACK 98304
#define KEEPALIVE_US (30 * 1000000LL)
#define RECONNECT_MIN_MS 1000
#define RECONNECT_MAX_MS 30000
#define RETRY_DELAY_MS 2000 /* backoff before the one retry on a cold connect */
#define LIST_TIMEOUT_US 10000000 /* hard cap on a `tmux ls` listing */

typedef struct {
    int host;
    int tab;
    ssh_channel ch;
    bool alive;  /* ch != NULL */
    bool wanted; /* UI wants this tab; survives a session loss for re-attach */
    bool tmux;   /* false = plain ssh shell (re-attach must not run tmux) */
    char sess[SSHM_SESS_LEN];
    int cols, rows;
} chan_t;

typedef struct {
    int host;
    ssh_session ses;
    bool connected;
    int refcount; /* number of wanted channels (informational) */
    chan_t chans[MAX_CHANS];
    QueueHandle_t cmdq;
    TaskHandle_t task;
    int64_t last_activity;
    /* non-blocking `tmux ls` listing state */
    ssh_channel list_ch;
    bool listing;
    int64_t list_t0; /* listing start; hard timeout (a hung tmux ls must
                      * not wedge the dropdown forever — no EOF arrives) */
    char *list_acc;
    int list_acc_len;
    /* non-blocking `tmux kill-session` state (own channel: a listing may be
     * in flight when a kill is queued) */
    ssh_channel kill_ch;
    int64_t kill_t0;
    char kill_name[SSHM_SESS_LEN]; /* reported back in the SSHM_KILLED event */
    /* Held terminal data when the event queue was full (backpressure):
     * a ring of whole chunk records (tab + data), flushed before the next
     * channel read. The SSH side never blocks and (almost) never drops —
     * the UI coalesces per render cycle and catches up. */
    uint8_t *pend; /* PEND_CAP * sizeof(pend_rec_t), PSRAM */
    int pend_head;
    int pend_count;
    bool ka_fail; /* keepalive request failed: force session-lost cleanup */
    int ka_strikes; /* consecutive keepalive failures (3 -> session lost) */
} host_t;

/* One held chunk: tab attribution survives queue-full (the old single-slot
 * pending lost it when two tabs backed up at once). */
typedef struct {
    int tab;
    int len;
    uint8_t data[SSHM_DATA_MAX];
} pend_rec_t;
#define PEND_CAP 16 /* ~65 KB PSRAM per host */

static host_t s_hosts[MAX_HOSTS];
static QueueHandle_t s_evq;
static void *s_ev_store;
static void *s_cmd_store[MAX_HOSTS];

/* Runtime host list, filled from the tailnet peer table by sshm_set_hosts()
 * (see ml.c). Empty until MicroLink reports online peers. Written from the
 * microlink task, read from ssh tasks + ui_task → mutex-guarded. */
static ssh_host_t s_host_list[MAX_HOSTS];
static int s_host_n;
static SemaphoreHandle_t s_host_lock;

typedef struct {
    enum { CMD_LIST, CMD_OPEN, CMD_CLOSE, CMD_INPUT, CMD_RESIZE, CMD_KILL } op;
    int tab;
    bool tmux; /* CMD_OPEN: false = plain shell channel */
    char session[SSHM_SESS_LEN];
    int cols, rows;
    uint8_t data[SSHM_DATA_MAX];
    int data_len;
} cmd_t;

static void post_ev(const sshm_ev_t *ev)
{
    if (s_evq == NULL) {
        /* Queue creation failed at sshm_init: every event is lost from here —
         * log once, loudly, instead of silently half-disabling SSH. */
        static bool logged;
        if (!logged) {
            logged = true;
            ESP_LOGE(TAG, "event queue unavailable — SSH events dropped");
        }
        return;
    }
    if (xQueueSend(s_evq, ev, 0) != pdTRUE) {
        ESP_LOGW(TAG, "event queue full (type %d)", (int)ev->type);
    }
}

static host_t *host_by_idx(int idx)
{
    if (idx < 0 || idx >= MAX_HOSTS) {
        return NULL;
    }
    return &s_hosts[idx];
}

/* Queue backed by PSRAM-preferred storage (falls back to internal heap).
 * Layout mirrors IDF's own esp_wifi adapter: one buffer holding the
 * StaticQueue_t followed by the item storage. */
static QueueHandle_t psram_queue(uint32_t len, uint32_t item_size, void **store_out)
{
    size_t total = sizeof(StaticQueue_t) + (size_t)len * item_size;
    uint8_t *store = heap_caps_malloc_prefer(total, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (store == NULL) {
        return NULL;
    }
    *store_out = store;
    return xQueueCreateStatic(len, item_size, store + sizeof(StaticQueue_t),
                              (StaticQueue_t *)store);
}

/* ---------- connection ---------- */

static int host_connect(host_t *h)
{
    ssh_host_t hc;
    if (!sshm_host_copy(h->host, &hc)) {
        return -1;
    }
    ssh_key pk = sshkey_privkey();
    if (pk == NULL) {
        ESP_LOGE(TAG, "h%d: no device key loaded", h->host);
        return -3;
    }
    int port = hc.port;
    int verbosity = SSH_LOG_WARN;
    /* Host-key verification OFF: tailnet membership is the safety net (a peer
     * must be on our tailnet to be listed), and there is no known_hosts store
     * (no filesystem partition). */
    int strict = 0;
    int timeout = 10;
    int on = 1;
    /* Config-file processing OFF: libssh expands ~/.ssh/config via $HOME/
     * getpwuid — neither exists on bare-metal newlib, so ssh_connect() aborts
     * with "Failed to process system configuration files" before any TCP. */
    bool no_config = false;

    /* A cold tailnet peer can race the on-demand WireGuard handshake, so the
     * first TCP connect may fail while the tunnel is still coming up: wait
     * briefly and retry once before giving up (plan B5). */
    for (int attempt = 0;; attempt++) {
        h->ses = ssh_new();
        if (h->ses == NULL) {
            return -1;
        }
        /* A KEX option failure is fatal: continuing could negotiate classical
         * KEX, which defeats the post-quantum-only policy. */
        if (ssh_options_set(h->ses, SSH_OPTIONS_KEY_EXCHANGE, PQ_KEX) != SSH_OK) {
            ESP_LOGE(TAG, "h%d PQ KEX option failed: %s", h->host,
                     ssh_get_error(h->ses));
            ssh_free(h->ses);
            h->ses = NULL;
            return -2;
        }

        /* Other option-set failures mean a malformed host entry — log, don't
         * abort: ssh_connect() will fail loudly anyway. */
        int orc = 0;
        orc |= ssh_options_set(h->ses, SSH_OPTIONS_HOST, hc.addr);
        orc |= ssh_options_set(h->ses, SSH_OPTIONS_PORT, &port);
        orc |= ssh_options_set(h->ses, SSH_OPTIONS_USER, hc.user);
        orc |= ssh_options_set(h->ses, SSH_OPTIONS_TIMEOUT, &timeout);
        orc |= ssh_options_set(h->ses, SSH_OPTIONS_LOG_VERBOSITY, &verbosity);
        orc |= ssh_options_set(h->ses, SSH_OPTIONS_STRICTHOSTKEYCHECK, &strict);
        orc |= ssh_options_set(h->ses, SSH_OPTIONS_PUBKEY_AUTH, &on);
        orc |= ssh_options_set(h->ses, SSH_OPTIONS_PROCESS_CONFIG, &no_config);
        if (orc != SSH_OK) {
            ESP_LOGW(TAG, "h%d option set: %s", h->host, ssh_get_error(h->ses));
        }

        int rc = ssh_connect(h->ses);
        if (rc == SSH_OK) {
            const char *kex = ssh_get_kex_algo(h->ses);
            if (!pq_kex_selected(kex)) {
                ESP_LOGE(TAG, "h%d refused non-PQ KEX: %s", h->host,
                         kex != NULL ? kex : "unknown");
                ssh_disconnect(h->ses);
                ssh_free(h->ses);
                h->ses = NULL;
                return -2;
            }
            ESP_LOGI(TAG, "h%d KEX %s", h->host, kex);
            break;
        }
        ESP_LOGW(TAG, "h%d connect %s failed (attempt %d): %s", h->host,
                 hc.addr, attempt + 1, ssh_get_error(h->ses));
        ssh_free(h->ses);
        h->ses = NULL;
        if (attempt >= 1) {
            return -2;
        }
        vTaskDelay(pdMS_TO_TICKS(RETRY_DELAY_MS));
    }

    int auth = ssh_userauth_publickey(h->ses, hc.user, pk);
    if (auth != SSH_AUTH_SUCCESS) {
        ESP_LOGW(TAG, "h%d auth failed (status %d): %s", h->host, auth,
                 ssh_get_error(h->ses));
        ssh_disconnect(h->ses);
        ssh_free(h->ses);
        h->ses = NULL;
        return -3;
    }

    h->connected = true;
    h->last_activity = esp_timer_get_time();
    /* Kernel TCP keepalive on the SSH socket: a silently dead path (wg/peer
     * black-hole) otherwise blocks reads for ~15 min of TCP retransmits —
     * the deck looked frozen with no data and no error. Probes every 5 s
     * after 10 s idle, 3 misses -> socket error -> read/keepalive fails ->
     * session-lost reconnect. Idle shells are unaffected (probes acked). */
    {
        int fd = ssh_get_fd(h->ses);
        if (fd >= 0) {
            int on = 1, idle = 10, intvl = 5, cnt = 3;
            setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
            setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
            setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
            setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
        }
    }
    ESP_LOGI(TAG, "h%d connected to %s", h->host, hc.addr);
    return 0;
}

static void host_free_session(host_t *h)
{
    if (h->ses) {
        ssh_disconnect(h->ses);
        ssh_free(h->ses);
        h->ses = NULL;
    }
    h->connected = false;
}

/* ---------- channel bookkeeping ---------- */

static void recount_refcount(host_t *h)
{
    int n = 0;
    for (int i = 0; i < MAX_CHANS; i++) {
        if (h->chans[i].wanted) {
            n++;
        }
    }
    h->refcount = n;
}

static bool session_name_ok(const char *s)
{
    if (!s || !*s || strlen(s) >= SSHM_SESS_LEN) {
        return false;
    }
    for (const char *p = s; *p; p++) {
        char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

static int chan_open_tmux(host_t *h, int tab, const char *session, int cols,
                          int rows, ssh_channel *out)
{
    ssh_channel ch = ssh_channel_new(h->ses);
    if (ch == NULL) {
        return -1;
    }
    if (ssh_channel_open_session(ch) != SSH_OK) {
        ssh_channel_free(ch);
        return -1;
    }
    if (ssh_channel_request_pty_size(ch, "xterm-256color", cols, rows) != SSH_OK) {
        ssh_channel_send_eof(ch);
        ssh_channel_free(ch);
        return -1;
    }
    char cmd[80];
    snprintf(cmd, sizeof(cmd), "tmux new -A -s %s", session);
    if (ssh_channel_request_exec(ch, cmd) != SSH_OK) {
        ESP_LOGW(TAG, "h%d exec '%s' failed: %s", h->host, cmd,
                 ssh_get_error(h->ses));
        ssh_channel_send_eof(ch);
        ssh_channel_free(ch);
        return -1;
    }
    *out = ch;
    return 0;
}

/* Plain ssh shell (no tmux): pty + request_shell.
 * Explicit cooked-mode terminal modes: ssh_channel_request_pty_size() encodes
 * the modes of the LOCAL tty — on the deck there is none, so the remote pty
 * came up raw+no-echo (typed input invisible until Enter). */
static int chan_open_shell(host_t *h, int cols, int rows, ssh_channel *out)
{
    /* SSH pty-req mode list: opcode + 4-byte BE value, 0 = end */
    static const unsigned char modes[] = {
        38, 0, 0, 0, 1,   /* IXON */
        50, 0, 0, 0, 1,   /* ISIG */
        51, 0, 0, 0, 1,   /* ICANON */
        53, 0, 0, 0, 1,   /* ECHO */
        54, 0, 0, 0, 1,   /* ECHOE */
        55, 0, 0, 0, 1,   /* ECHOK */
        56, 0, 0, 0, 1,   /* ECHONL */
        59, 0, 0, 0, 1,   /* IEXTEN */
        70, 0, 0, 0, 1,   /* OPOST */
        72, 0, 0, 0, 1,   /* ONLCR */
        0,
    };
    ssh_channel ch = ssh_channel_new(h->ses);
    if (ch == NULL) {
        return -1;
    }
    if (ssh_channel_open_session(ch) != SSH_OK) {
        ssh_channel_free(ch);
        return -1;
    }
    if (ssh_channel_request_pty_size_modes(ch, "xterm-256color", cols, rows,
                                           modes, sizeof(modes) - 1) != SSH_OK) {
        ssh_channel_send_eof(ch);
        ssh_channel_free(ch);
        return -1;
    }
    if (ssh_channel_request_shell(ch) != SSH_OK) {
        ssh_channel_send_eof(ch);
        ssh_channel_free(ch);
        return -1;
    }
    *out = ch;
    return 0;
}

/* Open per mode: tmux session (attach-or-create) or plain shell. */
static int chan_open_any(host_t *h, const char *sess, bool tmux, int cols,
                         int rows, ssh_channel *out)
{
    if (tmux) {
        return chan_open_tmux(h, 0, sess, cols, rows, out);
    }
    return chan_open_shell(h, cols, rows, out);
}

/* Live channel for a tab (input/resize target). */
static chan_t *chan_find_live(host_t *h, int tab)
{
    for (int i = 0; i < MAX_CHANS; i++) {
        if (h->chans[i].alive && h->chans[i].tab == tab) {
            return &h->chans[i];
        }
    }
    return NULL;
}

/* Any channel slot owned by a tab (open/close target), live or wanted-only. */
static chan_t *chan_find_any(host_t *h, int tab)
{
    for (int i = 0; i < MAX_CHANS; i++) {
        if ((h->chans[i].alive || h->chans[i].wanted) && h->chans[i].tab == tab) {
            return &h->chans[i];
        }
    }
    return NULL;
}

static chan_t *chan_free_slot(host_t *h)
{
    for (int i = 0; i < MAX_CHANS; i++) {
        if (!h->chans[i].alive && !h->chans[i].wanted) {
            return &h->chans[i];
        }
    }
    return NULL;
}

static void chan_release(host_t *h, chan_t *c)
{
    if (c->ch) {
        /* send_eof packs into the session buffer: unsafe once the session is
         * disconnected (crash: ssh_buffer_add_data store fault). */
        if (ssh_is_connected(h->ses)) {
            ssh_channel_send_eof(c->ch);
        }
        ssh_channel_free(c->ch);
        c->ch = NULL;
    }
    c->alive = false;
}

/* ---------- non-blocking `tmux ls` ---------- */

static void listing_finalize(host_t *h, bool ok)
{
    sshm_ev_t ev = {0};
    ev.host = h->host;
    ev.tab = -1;
    if (!ok) {
        ev.type = SSHM_FAILED;
        ev.err = -5;
    } else {
        ev.type = SSHM_SESSIONS;
        if (h->list_acc && h->list_acc_len > 0) {
            h->list_acc[h->list_acc_len] = '\0';
            char *line = h->list_acc;
            while (*line && ev.n_sessions < SSHM_SESS_MAX) {
                char *nl = strchr(line, '\n');
                if (nl) {
                    *nl = '\0';
                }
                int len = strlen(line);
                if (len > 0 && line[len - 1] == '\r') {
                    line[len - 1] = '\0';
                    len--;
                }
                if (len > 0 && len < SSHM_SESS_LEN) {
                    memcpy(ev.sessions[ev.n_sessions], line, len);
                    ev.sessions[ev.n_sessions][len] = '\0';
                    ev.n_sessions++;
                }
                if (!nl) {
                    break;
                }
                line = nl + 1;
            }
        }
    }
    if (h->list_ch) {
        ssh_channel_send_eof(h->list_ch);
        ssh_channel_free(h->list_ch);
        h->list_ch = NULL;
    }
    h->listing = false;
    h->list_acc_len = 0;
    ESP_LOGI(TAG, "h%d: listing done ok=%d n=%d", h->host, ok, ev.n_sessions);
    post_ev(&ev);
}

/* Drain stderr of a channel (discard): ssh_channel_is_eof() stays false while
 * ANY stream has unread data — tmux writes its diagnostics ("no server
 * running…") to stderr, so an unread stderr wedges every EOF check. */
static void drain_stderr(ssh_channel ch)
{
    char sink[128];
    for (int i = 0; i < 64; i++) { /* bounded per call; continue next tick */
        if (ssh_channel_read_timeout(ch, sink, sizeof(sink), 1, 10) <= 0) {
            return;
        }
    }
}

/* Drain a few bytes of the pending `tmux ls` per call; never blocks the task. */
static void service_listing(host_t *h)
{
    if (!h->listing || !h->list_ch || !h->list_acc) {
        return;
    }
    if (esp_timer_get_time() - h->list_t0 > LIST_TIMEOUT_US) {
        ESP_LOGW(TAG, "h%d: tmux ls timed out (ssh err: %s)", h->host,
                 h->ses ? ssh_get_error(h->ses) : "?");
        listing_finalize(h, false);
        return;
    }
    int cap = SSHM_DATA_MAX;
    if (h->list_acc_len >= cap) {
        listing_finalize(h, true); /* truncated; parse what we have */
        return;
    }
    int n = ssh_channel_read_timeout(h->list_ch, h->list_acc + h->list_acc_len,
                                     cap - h->list_acc_len, 0, 10);
    if (n > 0) {
        h->list_acc_len += n;
        return; /* keep reading on the next poll */
    }
    if (n == SSH_ERROR) {
        listing_finalize(h, false); /* real error */
        return;
    }
    /* n == 0: stdout quiet — drain stderr, then the EOF checks can see it. */
    drain_stderr(h->list_ch);
    if (ssh_channel_is_eof(h->list_ch) || ssh_channel_is_closed(h->list_ch)) {
        listing_finalize(h, true); /* tmux ls finished; parse what we have */
        return;
    }
    /* no data yet, channel alive: wait. */
}

/* ---------- non-blocking `tmux kill-session` ---------- */

static void kill_finalize(host_t *h, int status) /* status: 0 = killed */
{
    sshm_ev_t ev = {0};
    ev.host = h->host;
    ev.tab = -1;
    if (status == 0) {
        ev.type = SSHM_KILLED;
        snprintf(ev.sessions[0], SSHM_SESS_LEN, "%s", h->kill_name);
        ev.n_sessions = 1;
    } else {
        ev.type = SSHM_FAILED;
        ev.err = -10;
    }
    if (h->kill_ch) {
        ssh_channel_send_eof(h->kill_ch);
        ssh_channel_free(h->kill_ch);
        h->kill_ch = NULL;
    }
    ESP_LOGI(TAG, "h%d: kill '%s' status %d", h->host, h->kill_name, status);
    post_ev(&ev);
}

/* Drain a kill's stderr, then EOF -> exit status decides the event. Never
 * blocks the task (same pattern as service_listing). */
static void service_kill(host_t *h)
{
    if (!h->kill_ch) {
        return;
    }
    if (esp_timer_get_time() - h->kill_t0 > LIST_TIMEOUT_US) {
        ESP_LOGW(TAG, "h%d: kill timed out (ssh err: %s)", h->host,
                 h->ses ? ssh_get_error(h->ses) : "?");
        kill_finalize(h, -1);
        return;
    }
    drain_stderr(h->kill_ch);
    if (ssh_channel_is_eof(h->kill_ch) || ssh_channel_is_closed(h->kill_ch)) {
        int status = ssh_channel_get_exit_status(h->kill_ch);
        kill_finalize(h, status == 0 ? 0 : -1);
    }
}

/* ---------- command handling ---------- */

static void handle_cmd(host_t *h, cmd_t *cmd)
{
    h->last_activity = esp_timer_get_time();
    sshm_ev_t ev = {0};
    ev.host = h->host;
    ev.tab = cmd->tab;

    switch (cmd->op) {
    case CMD_LIST: {
        if (h->listing) {
            return; /* a listing is already in flight; ignore the duplicate */
        }
        if (!h->list_acc) {
            ev.type = SSHM_FAILED;
            ev.err = -4;
            post_ev(&ev);
            return;
        }
        ssh_channel ch = ssh_channel_new(h->ses);
        if (ch == NULL || ssh_channel_open_session(ch) != SSH_OK) {
            if (ch) {
                ssh_channel_free(ch);
            }
            ev.type = SSHM_FAILED;
            ev.err = -4;
            post_ev(&ev);
            return;
        }
        if (ssh_channel_request_exec(ch, "tmux ls -F '#{session_name}'") != SSH_OK) {
            ssh_channel_send_eof(ch);
            ssh_channel_free(ch);
            ev.type = SSHM_FAILED;
            ev.err = -5;
            post_ev(&ev);
            return;
        }
        ESP_LOGI(TAG, "h%d: tmux ls exec ok, draining", h->host);
        /* Do not read here: results arrive incrementally via service_listing. */
        h->list_ch = ch;
        h->listing = true;
        h->list_t0 = esp_timer_get_time();
        h->list_acc_len = 0;
        return;
    }
    case CMD_KILL: {
        if (!session_name_ok(cmd->session)) {
            ev.type = SSHM_FAILED;
            ev.err = -10;
            post_ev(&ev);
            return;
        }
        ssh_channel ch = ssh_channel_new(h->ses);
        if (ch == NULL || ssh_channel_open_session(ch) != SSH_OK) {
            if (ch) {
                ssh_channel_free(ch);
            }
            ev.type = SSHM_FAILED;
            ev.err = -10;
            post_ev(&ev);
            return;
        }
        /* '=' forces an EXACT name match: tmux -t is prefix-match by default,
         * so "main" must not kill "main2". Whitelisted name => no quoting. */
        char cmdstr[SSHM_SESS_LEN + 32];
        snprintf(cmdstr, sizeof(cmdstr), "tmux kill-session -t '=%s'", cmd->session);
        if (ssh_channel_request_exec(ch, cmdstr) != SSH_OK) {
            ssh_channel_send_eof(ch);
            ssh_channel_free(ch);
            ev.type = SSHM_FAILED;
            ev.err = -10;
            post_ev(&ev);
            return;
        }
        /* kill-session prints nothing on success; diagnostics go to stderr.
         * Drain non-blocking via service_kill; exit status decides the event. */
        h->kill_ch = ch;
        h->kill_t0 = esp_timer_get_time();
        snprintf(h->kill_name, sizeof(h->kill_name), "%s", cmd->session);
        return;
    }
    case CMD_OPEN: {
        if (cmd->tmux && !session_name_ok(cmd->session)) {
            ev.type = SSHM_FAILED;
            ev.err = -6;
            post_ev(&ev);
            return;
        }
        chan_t *slot = chan_find_any(h, cmd->tab);
        if (slot == NULL) {
            slot = chan_free_slot(h);
        }
        if (slot == NULL) {
            ev.type = SSHM_FAILED;
            ev.err = -7;
            post_ev(&ev);
            return;
        }
        slot->wanted = true;
        slot->tab = cmd->tab;
        slot->tmux = cmd->tmux;
        memcpy(slot->sess, cmd->session, strlen(cmd->session) + 1);
        slot->cols = cmd->cols;
        slot->rows = cmd->rows;
        ssh_channel ch = NULL;
        if (chan_open_any(h, cmd->session, cmd->tmux, cmd->cols, cmd->rows, &ch) != 0) {
            slot->wanted = false;
            recount_refcount(h);
            ev.type = SSHM_FAILED;
            ev.err = -8;
            post_ev(&ev);
            return;
        }
        slot->ch = ch;
        slot->alive = true;
        recount_refcount(h);
        ev.type = SSHM_TAB_OPEN;
        post_ev(&ev);
        return;
    }
    case CMD_CLOSE: {
        chan_t *c = chan_find_any(h, cmd->tab);
        if (c) {
            chan_release(h, c);
            c->wanted = false;
            recount_refcount(h);
        }
        return; /* UI-initiated close: no EOF event */
    }
    case CMD_INPUT: {
        chan_t *c = chan_find_live(h, cmd->tab);
        if (!c) {
            return;
        }
        int off = 0;
        while (off < cmd->data_len) {
            int n = ssh_channel_write(c->ch, cmd->data + off, cmd->data_len - off);
            if (n <= 0) {
                ESP_LOGW(TAG, "h%d write failed: %s", h->host,
                         ssh_get_error(h->ses));
                break;
            }
            off += n;
        }
        return;
    }
    case CMD_RESIZE: {
        chan_t *c = chan_find_live(h, cmd->tab);
        if (c) {
            ssh_channel_change_pty_size(c->ch, cmd->cols, cmd->rows);
        }
        return;
    }
    default:
        return;
    }
}

/* ---------- per-host task ---------- */

static void host_task(void *arg)
{
    host_t *h = arg;
    /* cmd (4 KB) + read buf (4 KB) + ev (4 KB): PSRAM-preferred so the ssh
     * task costs ~nothing on the internal heap; one ev is reused — post_ev
     * copies it into the queue before returning. */
    cmd_t *cmd = heap_caps_malloc_prefer(sizeof(cmd_t), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    char *buf = heap_caps_malloc_prefer(SSHM_DATA_MAX, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    sshm_ev_t *ev = heap_caps_malloc_prefer(sizeof(sshm_ev_t), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (cmd) {
        memset(cmd, 0, sizeof(*cmd));
    }
    if (buf) {
        memset(buf, 0, SSHM_DATA_MAX);
    }
    if (ev) {
        memset(ev, 0, sizeof(*ev));
    }
    if (cmd == NULL || buf == NULL || ev == NULL) {
        ESP_LOGE(TAG, "h%d task struct alloc failed", h->host);
        free(cmd);
        free(buf);
        free(ev);
        TaskHandle_t self = h->task;
        h->task = NULL;
        vTaskDeleteWithCaps(self);
        return;
    }

    if (host_connect(h) != 0) {
        ev->type = SSHM_FAILED;
        ev->host = h->host;
        ev->tab = -1;
        post_ev(ev);
        TaskHandle_t self = h->task;
        h->task = NULL;
        vTaskDeleteWithCaps(self); /* PSRAM stack: must delete via caps */
        return;
    }
    ev->type = SSHM_CONNECTED;
    ev->host = h->host;
    ev->tab = -1;
    post_ev(ev);

    int64_t last_ka = esp_timer_get_time();
    for (;;) {
        while (xQueueReceive(h->cmdq, cmd, 0) == pdTRUE) {
            handle_cmd(h, cmd);
        }
        /* Session-lost check FIRST: a keepalive failure below disconnects the
         * session, and reading freed channel buffers next iteration was a
         * NULL deref crash (ssh_buffer_get_len, MTVAL=0x4). */
        if (h->ka_fail || !ssh_is_connected(h->ses)) {
            h->ka_fail = false;
            h->ka_strikes = 0;
            /* Session lost: keep the tabs, reconnect, then re-attach. */
            ESP_LOGW(TAG, "h%d session lost, reconnecting", h->host);
            for (int i = 0; i < MAX_CHANS; i++) {
                if (h->chans[i].ch) {
                    /* free -> close -> send_eof: only safe while the session
                     * lives; a dead session's channel structs die with it */
                    if (ssh_is_connected(h->ses)) {
                        ssh_channel_free(h->chans[i].ch);
                    }
                    h->chans[i].ch = NULL;
                    h->chans[i].alive = false;
                }
            }
            if (h->list_ch) {
                if (ssh_is_connected(h->ses)) {
                    ssh_channel_free(h->list_ch);
                }
                h->list_ch = NULL;
                h->listing = false;
            }
            if (h->kill_ch) {
                if (ssh_is_connected(h->ses)) {
                    ssh_channel_free(h->kill_ch);
                }
                h->kill_ch = NULL;
            }
            ev->type = SSHM_LOST;
            ev->host = h->host;
            ev->tab = -1;
            post_ev(ev);
            host_free_session(h);

            int backoff_ms = RECONNECT_MIN_MS;
            while (!h->connected) {
                vTaskDelay(pdMS_TO_TICKS(backoff_ms));
                if (backoff_ms < RECONNECT_MAX_MS) {
                    backoff_ms *= 2;
                }
                host_connect(h); /* sets connected on success */
            }
            ev->type = SSHM_CONNECTED;
            ev->host = h->host;
            ev->tab = -1;
            post_ev(ev);

            for (int i = 0; i < MAX_CHANS; i++) {
                chan_t *c = &h->chans[i];
                if (!c->wanted || c->alive) {
                    continue;
                }
                ssh_channel ch = NULL;
                if (chan_open_any(h, c->sess, c->tmux, c->cols, c->rows, &ch) != 0) {
                    c->wanted = false;
                    recount_refcount(h);
                    ev->type = SSHM_FAILED;
                    ev->host = h->host;
                    ev->tab = c->tab;
                    ev->err = -8;
                    post_ev(ev);
                } else {
                    c->ch = ch;
                    c->alive = true;
                }
            }
            recount_refcount(h);
            last_ka = esp_timer_get_time();
            continue;
        }
        service_listing(h);
        service_kill(h);

        /* Flush data held from a previous full-queue tick first (the queue
         * drains one event per ui_task iteration; hold beats drop for a
         * sequential stream tmux cannot self-heal). */
        while (h->pend_count > 0) {
            pend_rec_t *r = &((pend_rec_t *)h->pend)[h->pend_head];
            sshm_ev_t pev = {0};
            pev.type = SSHM_DATA;
            pev.host = h->host;
            pev.tab = r->tab;
            pev.data_len = r->len;
            memcpy(pev.data, r->data, (size_t)r->len);
            if (xQueueSend(s_evq, &pev, 0) != pdTRUE) {
                break; /* still full: stop flushing, keep the rest */
            }
            h->pend_head = (h->pend_head + 1) % PEND_CAP;
            h->pend_count--;
        }

        for (int i = 0; i < MAX_CHANS; i++) {
            chan_t *c = &h->chans[i];
            if (!c->alive) {
                continue;
            }
            /* Drain in bursts: a btop frame is dozens of chunks; one read per
             * loop would lag the burst behind the 5 ms tick. */
            bool dead = false;
            for (int r = 0; r < 8; r++) {
                int n = ssh_channel_read_timeout(c->ch, buf, SSHM_DATA_MAX, 0, 10);
                if (n > 0) {
                    h->last_activity = esp_timer_get_time();
                    sshm_ev_t pev = {0};
                    pev.type = SSHM_DATA;
                    pev.host = h->host;
                    pev.tab = c->tab;
                    pev.data_len = n;
                    memcpy(pev.data, buf, (size_t)n);
                    if (xQueueSend(s_evq, &pev, 0) != pdTRUE) {
                        /* Queue full: hold in the ring (tab + data). Never
                         * block the SSH read — libssh buffers behind us and
                         * the UI catches up in one coalesced render. Ring
                         * full (sustained overload): overwrite oldest, loud.
                         * No ring (alloc failed): drop, loud. */
                        pend_rec_t *ring = (pend_rec_t *)h->pend;
                        if (ring == NULL) {
                            ESP_LOGW(TAG, "h%d queue full, chunk dropped (no pend ring)",
                                     h->host);
                        } else if (h->pend_count < PEND_CAP) {
                            pend_rec_t *r = &ring[(h->pend_head + h->pend_count) % PEND_CAP];
                            r->tab = c->tab;
                            r->len = n;
                            memcpy(r->data, buf, (size_t)n);
                            h->pend_count++;
                        } else {
                            pend_rec_t *r = &ring[h->pend_head];
                            r->tab = c->tab;
                            r->len = n;
                            memcpy(r->data, buf, (size_t)n);
                            h->pend_head = (h->pend_head + 1) % PEND_CAP;
                            ESP_LOGW(TAG, "h%d pend ring full, oldest chunk overwritten",
                                     h->host);
                        }
                        break;
                    }
                    continue;
                } else if (n == SSH_ERROR) {
                    ESP_LOGW(TAG, "h%d chan %d read error: %s", h->host, c->tab,
                             ssh_get_error(h->ses));
                    chan_release(h, c);
                    c->wanted = false;
                    recount_refcount(h);
                    ev->type = SSHM_EOF;
                    ev->host = h->host;
                    ev->tab = c->tab;
                    post_ev(ev);
                    dead = true;
                    break;
                } else {
                    break; /* n == 0 (timeout) or SSH_AGAIN: quiet for now */
                }
            }
            if (dead) {
                continue;
            }
            /* Drain stderr first: unread stderr keeps is_eof() false. */
            drain_stderr(c->ch);
            if (ssh_channel_is_eof(c->ch) || ssh_channel_is_closed(c->ch)) {
                chan_release(h, c);
                c->wanted = false;
                recount_refcount(h);
                ev->type = SSHM_EOF;
                ev->host = h->host;
                ev->tab = c->tab;
                post_ev(ev);
                h->last_activity = esp_timer_get_time();
            }
        }

        int64_t now = esp_timer_get_time();
        if (now - last_ka > KEEPALIVE_US) {
            last_ka = now;
            /* reply=0 (fire-and-forget): reply=1 BLOCKS waiting for the
             * server's response packet — an idle path has none, so the
             * request timed out (-1) and killed perfectly healthy sessions
             * every 30 s ("drops when empty"). rc<0 now means the send
             * itself failed: a true path death. */
            int rc = ssh_global_request(h->ses, "keepalive@openssh.com", NULL, 0);
            if (rc != SSH_OK) {
                /* Three strikes before declaring death: a truly dead path
                 * also trips the kernel keepalive probes (hard socket
                 * error -> ssh_is_connected false) well before that. */
                if (++h->ka_strikes >= 3) {
                    ESP_LOGW(TAG, "h%d keepalive send failed x3 (%d): %s", h->host,
                             rc, ssh_get_error(h->ses));
                    h->ka_fail = true;
                }
            } else {
                h->ka_strikes = 0;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    /* not reached: the loop above never returns */
}

static void ensure_task(host_t *h)
{
    if (h->task != NULL) {
        return;
    }
    /* Stack from PSRAM: the internal heap is too fragmented for a 32 KB task
     * once WiFi + tailnet are up ("task create failed" on connect). TCB stays
     * internal (xTaskCreateWithCaps requirement); internal fallback covers
     * boards without PSRAM. */
    BaseType_t rc =
        xTaskCreateWithCaps(host_task, "ssh", TASK_STACK, h, 5, &h->task, MALLOC_CAP_SPIRAM);
    if (rc != pdPASS) {
        rc = xTaskCreate(host_task, "ssh", TASK_STACK, h, 5, &h->task);
    }
    if (rc != pdPASS) {
        h->task = NULL;
        ESP_LOGE(TAG, "h%d task create failed (int free %u B)", h->host,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        /* sshm_ev_t is ~4 KB — heap so small caller tasks (kbd/usb 8 KB)
         * can't overflow building it. */
        sshm_ev_t *ev = calloc(1, sizeof(sshm_ev_t));
        if (ev) {
            ev->type = SSHM_FAILED;
            ev->host = h->host;
            ev->tab = -1;
            ev->err = -9;
            post_ev(ev);
            free(ev);
        }
    }
}

static void queue_cmd(host_t *h, cmd_t *cmd)
{
    ensure_task(h);
    if (xQueueSend(h->cmdq, cmd, 0) != pdTRUE) {
        ESP_LOGW(TAG, "h%d cmd queue full", h->host);
    }
}

/* ---------- public API ---------- */

void sshm_set_hosts(const ssh_host_t *hosts, int n)
{
    if (n < 0) {
        n = 0;
    }
    if (n > MAX_HOSTS) {
        n = MAX_HOSTS;
    }
    if (s_host_lock == NULL) {
        s_host_lock = xSemaphoreCreateMutex();
        if (s_host_lock == NULL) {
            ESP_LOGE(TAG, "host-list mutex unavailable");
            return;
        }
    }
    xSemaphoreTake(s_host_lock, portMAX_DELAY);
    for (int i = 0; i < n; i++) {
        s_host_list[i] = hosts[i];
    }
    s_host_n = n;
    xSemaphoreGive(s_host_lock);
}

int sshm_host_count(void)
{
    if (s_host_lock == NULL) {
        return 0;
    }
    xSemaphoreTake(s_host_lock, portMAX_DELAY);
    int n = s_host_n;
    xSemaphoreGive(s_host_lock);
    return n;
}

bool sshm_host_copy(int idx, ssh_host_t *out)
{
    if (out == NULL || idx < 0 || idx >= MAX_HOSTS || s_host_lock == NULL) {
        return false;
    }
    xSemaphoreTake(s_host_lock, portMAX_DELAY);
    bool ok = idx < s_host_n;
    if (ok) {
        *out = s_host_list[idx];
    }
    xSemaphoreGive(s_host_lock);
    return ok;
}

void sshm_init(void)
{
    if (s_host_lock == NULL) {
        s_host_lock = xSemaphoreCreateMutex();
        if (s_host_lock == NULL) {
            ESP_LOGE(TAG, "host-list mutex unavailable");
        }
    }

    /* libssh expands ~ paths via $HOME (getpwuid/passwd don't exist on
     * bare-metal newlib) — without it ssh_connect()/ssh_options_apply()
     * abort ("Failed to process system configuration files" / "Couldn't
     * apply options"). Point HOME at "/": sshdir/known_hosts/config expand
     * to paths that don't exist, and libssh skips missing files (nothing
     * writes to them: host-key checks are off). */
    setenv("HOME", "/", 1);

    /* libssh needs explicit init on this port: the component build disables
     * the auto-init constructor (port/config.h), so nothing else initializes
     * it. Refcounted/idempotent — sshkey_load() may call it too. */
    if (ssh_init() != SSH_OK) {
        ESP_LOGE(TAG, "ssh_init failed");
    }

    s_evq = psram_queue(EV_QUEUE_LEN, sizeof(sshm_ev_t), &s_ev_store);
    if (s_evq == NULL) {
        ESP_LOGW(TAG, "event queue PSRAM alloc failed; using internal heap");
        s_evq = xQueueCreate(EV_QUEUE_LEN, sizeof(sshm_ev_t));
    }
    for (int i = 0; i < MAX_HOSTS; i++) {
        s_hosts[i].host = i;
        s_hosts[i].cmdq = psram_queue(CMD_QUEUE_LEN, sizeof(cmd_t), &s_cmd_store[i]);
        if (s_hosts[i].cmdq == NULL) {
            ESP_LOGW(TAG, "h%d cmd queue PSRAM alloc failed; using internal heap", i);
            s_hosts[i].cmdq = xQueueCreate(CMD_QUEUE_LEN, sizeof(cmd_t));
        }
        s_hosts[i].list_acc = heap_caps_malloc(SSHM_DATA_MAX + 1, MALLOC_CAP_SPIRAM);
        s_hosts[i].pend = heap_caps_malloc(PEND_CAP * sizeof(pend_rec_t),
                                           MALLOC_CAP_SPIRAM);
        if (s_hosts[i].pend == NULL) {
            /* No backpressure ring: queue-full chunks drop with a warning
             * instead of NULL-derefing the flush/store paths. */
            ESP_LOGW(TAG, "h%d pend ring alloc failed — queue-full data will drop", i);
        }
    }
    sshkey_load(); /* on-device SSH identity (NVS); generated on first use */
}

bool sshm_next_event(sshm_ev_t *ev, int timeout_ms)
{
    if (s_evq == NULL) {
        /* sshm deferred (first-boot provisioning): yield instead of spinning —
         * callers poll this in a loop and would starve the idle task (WDT). */
        vTaskDelay(pdMS_TO_TICKS(timeout_ms));
        return false;
    }
    TickType_t ticks = (timeout_ms < 0) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    return xQueueReceive(s_evq, ev, ticks) == pdTRUE;
}

void sshm_list_sessions(int host)
{
    host_t *h = host_by_idx(host);
    if (!h) {
        return;
    }
    /* cmd_t is ~4 KB — callers run on small task stacks (kbd 4 KB, ui 8 KB),
     * so build it on the heap; the queue copies it out. */
    cmd_t *cmd = calloc(1, sizeof(cmd_t));
    if (cmd == NULL) {
        ESP_LOGE(TAG, "h%d cmd alloc failed", host);
        return;
    }
    cmd->op = CMD_LIST;
    cmd->tab = -1;
    queue_cmd(h, cmd);
    free(cmd);
}

void sshm_kill_session(int host, const char *session)
{
    host_t *h = host_by_idx(host);
    if (!h || session == NULL || !*session) {
        return;
    }
    /* cmd_t is ~4 KB — build on the heap (callers run on small stacks). */
    cmd_t *cmd = calloc(1, sizeof(cmd_t));
    if (cmd == NULL) {
        ESP_LOGE(TAG, "h%d cmd alloc failed", host);
        return;
    }
    cmd->op = CMD_KILL;
    cmd->tab = -1;
    size_t sl = strlen(session);
    if (sl >= SSHM_SESS_LEN) {
        sl = SSHM_SESS_LEN - 1;
    }
    memcpy(cmd->session, session, sl);
    cmd->session[sl] = '\0';
    queue_cmd(h, cmd);
    free(cmd);
}

bool sshm_open_tab(int host, int tab, const char *session, int cols, int rows,
                   bool tmux)
{
    host_t *h = host_by_idx(host);
    if (!h) {
        return false;
    }
    cmd_t *cmd = calloc(1, sizeof(cmd_t));
    if (cmd == NULL) {
        ESP_LOGE(TAG, "h%d cmd alloc failed", host);
        return false;
    }
    cmd->op = CMD_OPEN;
    cmd->tab = tab;
    cmd->tmux = tmux;
    cmd->cols = cols;
    cmd->rows = rows;
    size_t sl = session ? strlen(session) : 0;
    if (sl >= SSHM_SESS_LEN) {
        ESP_LOGW(TAG, "h%d session name truncated to %d chars", host,
                 SSHM_SESS_LEN - 1);
        sl = SSHM_SESS_LEN - 1;
    }
    if (sl > 0) {
        memcpy(cmd->session, session, sl);
    }
    cmd->session[sl] = '\0';
    queue_cmd(h, cmd);
    free(cmd);
    return true;
}

void sshm_close_tab(int host, int tab)
{
    host_t *h = host_by_idx(host);
    if (!h) {
        return;
    }
    cmd_t *cmd = calloc(1, sizeof(cmd_t));
    if (cmd == NULL) {
        ESP_LOGE(TAG, "h%d cmd alloc failed", host);
        return;
    }
    cmd->op = CMD_CLOSE;
    cmd->tab = tab;
    queue_cmd(h, cmd);
    free(cmd);
}

void sshm_send_input(int host, int tab, const uint8_t *data, int len)
{
    host_t *h = host_by_idx(host);
    if (!h || len <= 0 || len > SSHM_DATA_MAX) {
        return;
    }
    cmd_t *cmd = calloc(1, sizeof(cmd_t));
    if (cmd == NULL) {
        ESP_LOGE(TAG, "h%d cmd alloc failed", host);
        return;
    }
    if (len > SSHM_DATA_MAX) {
        ESP_LOGW(TAG, "h%d input truncated %d→%d", host, len, SSHM_DATA_MAX);
        len = SSHM_DATA_MAX;
    }
    cmd->op = CMD_INPUT;
    cmd->tab = tab;
    cmd->data_len = len;
    memcpy(cmd->data, data, len);
    queue_cmd(h, cmd);
    free(cmd);
}

void sshm_resize_tab(int host, int tab, int cols, int rows)
{
    host_t *h = host_by_idx(host);
    if (!h) {
        return;
    }
    cmd_t *cmd = calloc(1, sizeof(cmd_t));
    if (cmd == NULL) {
        ESP_LOGE(TAG, "h%d cmd alloc failed", host);
        return;
    }
    cmd->op = CMD_RESIZE;
    cmd->tab = tab;
    cmd->cols = cols;
    cmd->rows = rows;
    queue_cmd(h, cmd);
    free(cmd);
}