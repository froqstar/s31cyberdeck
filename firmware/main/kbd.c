/* Keyboard decoder: HID boot reports → LVGL keys / terminal bytes.
 *
 * Two report sources feed the same decode path (kbd_feed_report):
 *  - UART task (kbd_task below): the RP2040 keyboard (../README.md §Keyboard)
 *    emits an 8-byte USB HID boot report on every matrix state change over
 *    UART (115200 8N1); this task re-frames the byte stream.
 *  - USB HID keyboard (usbkbd.c): boot-protocol reports from any keyboard on
 *    the HS OTG Type-C port, via the espressif/usb_host_hid driver.
 *
 * Consecutive reports are diffed into press events and decoded two ways:
 *  - overlay mode (a UI dropdown/prompt is open): LVGL key codes for the
 *    keypad indev → lv_group focus nav / textarea input.
 *  - terminal mode: byte streams (printables, \r, \x7f, ESC sequences) fed to
 *    the active tmux tab via the term callback.
 */

#include <string.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"

#include "kbd.h"
#include "usbkbd.h"

static const char *TAG = "kbd";

/* HID Usage IDs (Keyboard & Keypad page 0x07; HID Usage Tables v1.21). */
#define U_ESC        0x29
#define U_BKSP       0x2A
#define U_TAB        0x2B
#define U_ENTER      0x28
#define U_RIGHT      0x4F
#define U_LEFT       0x50
#define U_DOWN       0x51
#define U_UP         0x52
#define U_PGUP       0x4B
#define U_PGDN       0x4E
#define U_HOME       0x4A
#define U_END        0x4F

#define MOD_LCTRL 0x01
#define MOD_LSHIFT 0x02
#define MOD_LALT 0x04
#define MOD_LGUI 0x08
#define MOD_RCTRL 0x10
#define MOD_RSHIFT 0x20
#define MOD_RALT 0x40
#define MOD_RGUI 0x80
#define MOD_CTRL (MOD_LCTRL | MOD_RCTRL)
#define MOD_SHIFT (MOD_LSHIFT | MOD_RSHIFT)
#define MOD_ALT (MOD_LALT | MOD_RALT)

typedef struct {
    uint8_t usage;
    char base;   /* unshifted ASCII */
    char shift;  /* shifted ASCII (0 = same as base) */
} keymap_t;

/* Letters a-z: 0x04..0x1D. Digits/punct: 0x1E..0x38. */
static const keymap_t KEYMAP[] = {
    {0x04, 'a', 'A'}, {0x05, 'b', 'B'}, {0x06, 'c', 'C'}, {0x07, 'd', 'D'},
    {0x08, 'e', 'E'}, {0x09, 'f', 'F'}, {0x0A, 'g', 'G'}, {0x0B, 'h', 'H'},
    {0x0C, 'i', 'I'}, {0x0D, 'j', 'J'}, {0x0E, 'k', 'K'}, {0x0F, 'l', 'L'},
    {0x10, 'm', 'M'}, {0x11, 'n', 'N'}, {0x12, 'o', 'O'}, {0x13, 'p', 'P'},
    {0x14, 'q', 'Q'}, {0x15, 'r', 'R'}, {0x16, 's', 'S'}, {0x17, 't', 'T'},
    {0x18, 'u', 'U'}, {0x19, 'v', 'V'}, {0x1A, 'w', 'W'}, {0x1B, 'x', 'X'},
    {0x1C, 'y', 'Y'}, {0x1D, 'z', 'Z'},
    {0x1E, '1', '!'}, {0x1F, '2', '@'}, {0x20, '3', '#'}, {0x21, '4', '$'},
    {0x22, '5', '%'}, {0x23, '6', '^'}, {0x24, '7', '&'}, {0x25, '8', '*'},
    {0x26, '9', '('}, {0x27, '0', ')'},
    {0x2C, ' ', ' '},
    {0x2D, '-', '_'}, {0x2E, '=', '+'}, {0x2F, '[', '{'}, {0x30, ']', '}'},
    {0x31, '\\', '|'}, {0x33, ';', ':'}, {0x34, '\'', '"'}, {0x35, '`', '~'},
    {0x36, ',', '<'}, {0x37, '.', '>'}, {0x38, '/', '?'},
};

static QueueHandle_t s_key_q;
static kbd_term_cb_t s_term_cb;
static kbd_scroll_cb_t s_scroll_cb;
static kbd_shortcut_cb_t s_shortcut_cb;
static volatile bool s_overlay = false;

/* Shared decode state: consecutive-report diff (press/release) for every
 * source. s_prev starts all-zeros (= all keys released), so the FIRST report
 * after boot is diffed too: a boot-protocol keyboard with idle 0 only emits
 * on change, making its first report the first keypress itself — gating that
 * behind a "have prev" flag ate exactly the first press (terminal or lock
 * screen) on every boot. s_dec_mutex serialises the producer contexts (kbd
 * task + USB HID driver task); with a single source there is no contention. */
static uint8_t s_prev[8];
static SemaphoreHandle_t s_dec_mutex;

/* Decoded actions of one report, dispatched AFTER s_dec_mutex is released —
 * the callbacks (LVGL key queue, term/scroll cbs) must not block the producer
 * task (USB HID driver / UART). */
typedef struct {
    enum { ACT_KEY, ACT_TERM, ACT_SCROLL, ACT_SHORTCUT } kind;
    uint32_t key;          /* ACT_KEY */
    int dir, page;         /* ACT_SCROLL */
    kbd_shortcut_t sc;     /* ACT_SHORTCUT */
    uint8_t bytes[4];      /* ACT_TERM */
    int nbytes;
} kbd_act_t;
#define ACT_MAX 8

static uint32_t decode_overlay(uint8_t usage, uint8_t mods);
static int decode_terminal(uint8_t usage, uint8_t mods, uint8_t *out, int outmax);
static kbd_shortcut_t decode_shortcut(uint8_t usage, uint8_t mods);

static void collect_report(kbd_act_t *acts, int *n_act, const uint8_t r[8],
                           const uint8_t prev[8])
{
    uint8_t mods = r[0];
    for (int i = 2; i < 8; i++) {
        uint8_t u = r[i];
        if (u == 0) {
            continue; /* unused slot */
        }
        /* Set membership, not slot position: some keyboards reorder the 6KRO
         * slots between reports (typematic / modifier changes) — a positional
         * diff would re-emit reordered keys as new presses. */
        bool held = false;
        for (int j = 2; j < 8; j++) {
            if (prev[j] == u) {
                held = true;
                break;
            }
        }
        if (held) {
            continue;
        }
        if (*n_act >= ACT_MAX) {
            ESP_LOGW(TAG, "report action overflow — dropped");
            continue;
        }
        kbd_act_t *a = &acts[*n_act];
        if (s_overlay) {
            uint32_t code = decode_overlay(u, mods);
            if (!code) {
                continue;
            }
            a->kind = ACT_KEY;
            a->key = code;
        } else {
            /* Global shortcuts first: Ctrl+T/W, Super+L, Ctrl+Tab,
             * Alt+Tab (view switch), Ctrl+/-/= (font) — the terminal must
             * not see these bytes.
             * Boot-protocol reports carry no auto-repeat: one step per tap. */
            kbd_shortcut_t sc =
                s_shortcut_cb ? decode_shortcut(u, mods) : KBD_SC_NONE;
            if (sc != KBD_SC_NONE) {
                a->kind = ACT_SHORTCUT;
                a->sc = sc;
                (*n_act)++;
                continue;
            }
            /* Scrollback navigation. Shift+arrows/PgUp/PgDn = line/page
             * scroll; BARE PgUp/PgDn/Home/End also scroll (they no longer
             * reach the terminal as \x1b[5~/\x1b[6~ — uniform client-side
             * scrollback UX; see openspec add-tab-scrollback). The overlay
             * close-on-typing rule lives in ui.c kbd_term_cb. */
            int dir = 0, page = 0;
            if (s_scroll_cb) {
                if (mods & MOD_SHIFT) {
                    switch (u) {
                    case U_UP:   dir = -1; break;
                    case U_DOWN: dir = +1; break;
                    case U_PGUP: dir = -1; page = 1; break;
                    case U_PGDN: dir = +1; page = 1; break;
                    default: break;
                    }
                } else {
                    switch (u) {
                    case U_PGUP: dir = -1; page = 1; break;
                    case U_PGDN: dir = +1; page = 1; break;
                    case U_HOME: page = 2; break; /* oldest */
                    case U_END:  page = 3; break; /* newest (live) */
                    default: break;
                    }
                }
            }
            if (dir != 0 || page >= 2) { /* page 2/3 = Home/End jumps (dir 0) */
                a->kind = ACT_SCROLL;
                a->dir = dir;
                a->page = page;
            } else if (s_term_cb) {
                a->nbytes = decode_terminal(u, mods, a->bytes, sizeof(a->bytes));
                if (a->nbytes <= 0) {
                    continue;
                }
                a->kind = ACT_TERM;
            } else {
                continue;
            }
        }
        (*n_act)++;
    }
}

static void dispatch_acts(const kbd_act_t *acts, int n_act)
{
    for (int i = 0; i < n_act; i++) {
        const kbd_act_t *a = &acts[i];
        switch (a->kind) {
        case ACT_KEY:
            if (s_key_q) {
                xQueueSend(s_key_q, &a->key, 0);
            }
            break;
        case ACT_SCROLL:
            if (s_scroll_cb) {
                s_scroll_cb(a->dir, a->page);
            }
            break;
        case ACT_SHORTCUT:
            if (s_shortcut_cb) {
                s_shortcut_cb(a->sc);
            }
            break;
        case ACT_TERM:
            if (s_term_cb) {
                s_term_cb(a->bytes, a->nbytes);
            }
            break;
        }
    }
}

void kbd_feed_report(const uint8_t r[8])
{
    /* Diff + decode under the mutex (shared prev state); dispatch (callbacks
     * that may block on the display lock) after releasing it. */
    kbd_act_t acts[ACT_MAX];
    int n_act = 0;
    xSemaphoreTake(s_dec_mutex, portMAX_DELAY);
    collect_report(acts, &n_act, r, s_prev);
    memcpy(s_prev, r, 8);
    xSemaphoreGive(s_dec_mutex);
    dispatch_acts(acts, n_act);
}

QueueHandle_t kbd_key_queue(void)
{
    return s_key_q;
}

void kbd_set_overlay_mode(bool overlay)
{
    s_overlay = overlay;
}

void kbd_set_term_cb(kbd_term_cb_t cb)
{
    s_term_cb = cb;
}

void kbd_set_scroll_cb(kbd_scroll_cb_t cb)
{
    s_scroll_cb = cb;
}

void kbd_set_shortcut_cb(kbd_shortcut_cb_t cb)
{
    s_shortcut_cb = cb;
}

static const keymap_t *find_key(uint8_t usage)
{
    for (unsigned i = 0; i < sizeof(KEYMAP) / sizeof(KEYMAP[0]); i++) {
        if (KEYMAP[i].usage == usage) {
            return &KEYMAP[i];
        }
    }
    return NULL;
}

/* Terminal-mode: one keycode press → byte stream. Returns bytes written. */
static int decode_terminal(uint8_t usage, uint8_t mods, uint8_t *out, int outmax)
{
    const keymap_t *km = find_key(usage);
    if (km) {
        char c = (mods & MOD_SHIFT) && km->shift ? km->shift : km->base;
        if (mods & MOD_CTRL) {
            if (c >= 'a' && c <= 'z') {
                if (outmax < 1) return 0;
                out[0] = (uint8_t)(c - 'a' + 1);
                return 1;
            }
            return 0; /* Ctrl + other: ignore */
        }
        if (mods & MOD_ALT) {
            if (outmax < 2) return 0;
            out[0] = 0x1b; /* Alt/Meta prefix (xterm style) */
            out[1] = (uint8_t)c;
            return 2;
        }
        if (mods & MOD_LGUI) {
            return 0; /* Super: not a terminal key */
        }
        if (outmax < 1) return 0;
        out[0] = (uint8_t)c;
        return 1;
    }
    switch (usage) {
    case U_ENTER: if (outmax >= 1) { out[0] = '\r'; return 1; } return 0;
    case U_BKSP:  if (outmax >= 1) { out[0] = 0x7f; return 1; } return 0;
    case U_TAB:   if (outmax >= 1) { out[0] = '\t'; return 1; } return 0;
    case U_ESC:   if (outmax >= 1) { out[0] = 0x1b; return 1; } return 0;
    case U_RIGHT: if (outmax >= 3) { memcpy(out, "\x1b[C", 3); return 3; } return 0;
    case U_LEFT:  if (outmax >= 3) { memcpy(out, "\x1b[D", 3); return 3; } return 0;
    case U_DOWN:  if (outmax >= 3) { memcpy(out, "\x1b[B", 3); return 3; } return 0;
    case U_UP:    if (outmax >= 3) { memcpy(out, "\x1b[A", 3); return 3; } return 0;
    case U_PGUP:  if (outmax >= 4) { memcpy(out, "\x1b[5~", 4); return 4; } return 0;
    case U_PGDN:  if (outmax >= 4) { memcpy(out, "\x1b[6~", 4); return 4; } return 0;
    default: return 0;
    }
}

/* Terminal-mode: global shortcut chords (checked BEFORE the terminal decode,
 * terminal mode only — overlay mode routes to the LVGL group instead).
 * Non-matching chords fall through to the terminal as before (Ctrl+L still
 * sends 0x0C; only Super+L is swallowed, which Super+anything dropped
 * already). */
static kbd_shortcut_t decode_shortcut(uint8_t usage, uint8_t mods)
{
    if (mods & (MOD_LGUI | MOD_RGUI)) {
        if (usage == 0x0F) { /* 'l' */
            return KBD_SC_LOCK;
        }
        return KBD_SC_NONE; /* other Super chords: terminal drops them too */
    }
    if (mods & MOD_CTRL) {
        if (mods & MOD_ALT) {
            return KBD_SC_NONE; /* AltGr (Ctrl+Alt on EU layouts): let the
                                 * Alt branch / terminal see it */
        }
        if (usage == 0x17) { /* 't' */
            return KBD_SC_NEW_TAB;
        }
        if (usage == 0x1A) { /* 'w' */
            return KBD_SC_CLOSE_TAB;
        }
        if (usage == U_TAB) {
            return (mods & MOD_SHIFT) ? KBD_SC_TAB_PREV : KBD_SC_TAB_NEXT;
        }
        if (usage == 0x2D) { /* '-': shrink the selected tab's font */
            return KBD_SC_FONT_DEC;
        }
        if (usage == 0x2E) { /* '=': grow. '+' is Shift on this key, so the
                              * '+' chord arrives as Ctrl+Shift+= (±Shift
                              * accepted — both land on 0x2E) */
            return KBD_SC_FONT_INC;
        }
        return KBD_SC_NONE;
    }
    if ((mods & MOD_ALT) && usage == U_TAB) {
        return KBD_SC_SWITCH_VIEW; /* dual view only; no-op in single */
    }
    return KBD_SC_NONE;
}

/* Overlay-mode: one keycode press → LVGL key code (0 = drop). */
static uint32_t decode_overlay(uint8_t usage, uint8_t mods)
{
    if (mods & (MOD_CTRL | MOD_LGUI)) {
        return 0; /* Ctrl/Super chords: not UI navigation */
    }
    const keymap_t *km = find_key(usage);
    if (km) {
        char c = (mods & MOD_SHIFT) && km->shift ? km->shift : km->base;
        return (uint32_t)(uint8_t)c;
    }
    switch (usage) {
    case U_ENTER: return LV_KEY_ENTER;
    case U_ESC:   return LV_KEY_ESC;
    case U_TAB:   return LV_KEY_NEXT;
    case U_BKSP:  return LV_KEY_BACKSPACE;
    case U_RIGHT:
    case U_DOWN:  return LV_KEY_NEXT;
    case U_LEFT:
    case U_UP:    return LV_KEY_PREV;
    default: return 0;
    }
}

static void kbd_task(void *arg)
{
    uint8_t stream[256];
    int stream_len = 0;

    while (1) {
        uint8_t chunk[64];
        int n = uart_read_bytes(CONFIG_CYBERDECK_KBD_UART_NUM, chunk, sizeof(chunk),
                                pdMS_TO_TICKS(50));
        if (n <= 0) {
            continue;
        }
        for (int i = 0; i < n; i++) {
            stream[stream_len++] = chunk[i];
            /* Re-frame into 8-byte boot reports; resync on a bad reserved byte. */
            while (stream_len >= 8) {
                if (stream[1] == 0) {
                    uint8_t r[8];
                    memcpy(r, stream, 8);
                    kbd_feed_report(r);
                    memmove(stream, stream + 8, stream_len - 8);
                    stream_len -= 8;
                } else {
                    memmove(stream, stream + 1, stream_len - 1);
                    stream_len--;
                }
            }
            /* stream_len < 8 after the resync loop — no runaway guard needed */
        }
    }
}

void kbd_start(void)
{
    s_key_q = xQueueCreate(16, sizeof(uint32_t));
    s_dec_mutex = xSemaphoreCreateMutex();

#if CONFIG_CYBERDECK_KBD_SOURCE_UART || CONFIG_CYBERDECK_KBD_SOURCE_BOTH
#if CONFIG_CYBERDECK_KBD_UART_RX_GPIO < 0
    ESP_LOGE(TAG, "keyboard UART RX GPIO not configured (CYBERDECK_KBD_UART_RX_GPIO); UART keyboard disabled");
#else
    const uart_port_t port = (uart_port_t)CONFIG_CYBERDECK_KBD_UART_NUM;
    uart_config_t cfg = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
    };
    if (uart_param_config(port, &cfg) != ESP_OK ||
        uart_set_pin(port, UART_PIN_NO_CHANGE, CONFIG_CYBERDECK_KBD_UART_RX_GPIO,
                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK ||
        uart_driver_install(port, 2048, 0, 0, NULL, 0) != ESP_OK) {
        ESP_LOGE(TAG, "UART %d init failed (RX GPIO %d)", port, CONFIG_CYBERDECK_KBD_UART_RX_GPIO);
    } else {
        ESP_LOGI(TAG, "keyboard UART %d @115200, RX GPIO %d", port, CONFIG_CYBERDECK_KBD_UART_RX_GPIO);
        if (xTaskCreate(kbd_task, "kbd", 8192, NULL, 4, NULL) != pdPASS) {
            ESP_LOGE(TAG, "kbd task create failed");
        }
    }
#endif
#endif

#if CONFIG_CYBERDECK_KBD_SOURCE_USB || CONFIG_CYBERDECK_KBD_SOURCE_BOTH
    usbkbd_start();
#endif
}