#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sshmgr.h" /* SSH_HOST_NAME_MAX, SSHM_SESS_LEN */

/* Persistent tab session log: the source of truth for session restore.
 *
 * A tab is a tmux view (`tmux new -A -s NAME`), so the session state lives
 * on the remote host — the deck only needs to remember WHICH tabs were open:
 * (host name, tmux session) pairs plus the per-tab font size. The list is
 * maintained by event: append on tab open, remove on tab close, update on
 * font change. At boot the UI re-opens every entry whose host is online
 * (flat list in pane 0 — no pane/split layout is persisted); entries whose
 * host is offline retry on the next host-list change.
 *
 * All calls run on the UI task under the display lock; sess_init() runs
 * once from app_main. */

#define SESS_MAX 12 /* = MAX_TABS (2 panes x TAB_CAP 6) */

typedef struct {
    char host[SSH_HOST_NAME_MAX]; /* short tailnet hostname (stable key) */
    char sess[SSHM_SESS_LEN];     /* tmux session name, or "shell" */
    uint8_t tmux;                 /* false = plain shell tab */
    uint8_t font_px;              /* terminal font size (12/14/16/18/20) */
} sess_ent_t;

void sess_init(void);
int sess_count(void);
bool sess_get(int idx, sess_ent_t *out);
/* Append (deduped by host+sess), persist. */
void sess_add(const char *host, const char *sess, bool tmux, uint8_t font_px);
/* Remove the first matching entry, persist. */
void sess_remove(const char *host, const char *sess);
/* Update the font size of the first matching entry, persist. */
void sess_set_font(const char *host, const char *sess, uint8_t font_px);