/* main_sim.c — native Linux simulator harness for the cyberdeck firmware.
 *
 * Compiles the REAL sshmgr.c + term.c against Linux shims (pthreads for
 * FreeRTOS, malloc for heap caps), links libssh + LVGL, and renders the
 * terminal offscreen (XRGB8888, FULL render mode).
 *
 * Modes:
 *   (default)    SDL window 1024x600; connect host 0, open a tmux session,
 *                type to use it. Requires a display.
 *   --png FILE   Headless: run --seconds, dump the framebuffer to FILE.ppm,
 *                exit. (Convert to .png with PIL/ImageMagick.)
 *   --selftest   Headless: connect, open a tmux session, run `echo MARKER`,
 *                verify the output, then kill the session and verify it is
 *                gone from `tmux ls`; print PASS/FAIL, exit.
 *
 * Common flags:
 *   --host N        host index (default 0)
 *   --session NAME  tmux session to attach/create (default "sim")
 *   --cols C --rows R   terminal grid (default 128x31)
 *   --font 16|12    cell font (default 16 -> spleen 8x16)
 *   --seconds S     auto-exit after S seconds (0 = run until closed)
 *
 * The host is registered at startup from compile-time SIM_* values (see
 * CMakeLists.txt); auth uses the in-memory test key from SIM_KEY_PATH.
 * No secrets are read from the environment here.
 */

#define _GNU_SOURCE
#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef SIM_NO_SDL
#include <SDL.h>
#endif

#include "esp_timer.h"
#include "lvgl.h"
#include "sshmgr.h"
#include "term.h"

extern const lv_font_t font_spleen16;
extern const lv_font_t font_spleen12;

#define SCREEN_W 1024
#define SCREEN_H 600

static volatile bool g_running = true;
static void on_signal(int s) { (void)s; g_running = false; }

/* ---------- offscreen framebuffer ---------- */
static uint8_t *g_fb = NULL; /* XRGB8888, SCREEN_W*SCREEN_H*4 bytes */
static lv_display_t *g_disp = NULL;

static void flush_cb(lv_display_t *d, const lv_area_t *area, uint8_t *px_map)
{
    (void)area; (void)px_map;
    /* FULL render mode renders the whole screen straight into g_fb. Signal the
     * display ready, otherwise LVGL considers the buffer busy and stops
     * rendering after the first frame (framebuffer goes stale). */
    lv_display_flush_ready(d);
}

static void dump_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "png: cannot open %s\n", path);
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    const uint32_t *px = (const uint32_t *)g_fb;
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        uint32_t v = px[i];
        fputc((v >> 16) & 0xFF, f); /* R */
        fputc((v >> 8) & 0xFF, f);  /* G */
        fputc(v & 0xFF, f);         /* B */
    }
    fclose(f);
    fprintf(stderr, "png: wrote %s\n", path);
}

/* ---------- event handling ---------- */
static term_t *g_term = NULL;
static int g_host = 0;
static bool g_got_marker = false;
static char g_marker[64] = {0};
static uint8_t *g_accum = NULL; /* accumulated SSHM_DATA for marker search */
static int g_accum_len = 0;
static int g_accum_cap = 0;
static bool g_connected = false;
static bool g_tab_open = false;
/* kill round-trip (selftest): session killed via sshm_kill_session, then the
 * post-kill listing must NOT contain it anymore */
static bool g_got_killed = false;
static bool g_kill_checked = false;
static bool g_kill_found = false;
static const char *g_sess_name = NULL;

static void accum_append(const uint8_t *d, int n)
{
    if (g_accum_len + n > g_accum_cap) {
        int ncap = g_accum_cap ? g_accum_cap * 2 : 4096;
        while (ncap < g_accum_len + n) ncap *= 2;
        uint8_t *na = realloc(g_accum, (size_t)ncap);
        if (!na) return;
        g_accum = na;
        g_accum_cap = ncap;
    }
    memcpy(g_accum + g_accum_len, d, (size_t)n);
    g_accum_len += n;
}

static void handle_event(sshm_ev_t *ev)
{
    switch (ev->type) {
    case SSHM_CONNECTED:
        g_connected = true;
        fprintf(stderr, "[ev] CONNECTED host %d\n", ev->host);
        break;
    case SSHM_LOST:
        fprintf(stderr, "[ev] LOST host %d (reconnect in progress)\n", ev->host);
        break;
    case SSHM_FAILED:
        fprintf(stderr, "[ev] FAILED host %d tab %d err %d\n", ev->host, ev->tab, ev->err);
        break;
    case SSHM_SESSIONS:
        fprintf(stderr, "[ev] SESSIONS host %d: %d\n", ev->host, ev->n_sessions);
        for (int i = 0; i < ev->n_sessions; i++) {
            fprintf(stderr, "       - %s\n", ev->sessions[i]);
        }
        if (g_got_killed && !g_kill_checked) {
            g_kill_checked = true;
            for (int i = 0; i < ev->n_sessions; i++) {
                if (g_sess_name && strcmp(ev->sessions[i], g_sess_name) == 0) {
                    g_kill_found = true;
                }
            }
        }
        break;
    case SSHM_KILLED:
        g_got_killed = true;
        fprintf(stderr, "[ev] KILLED host %d sess '%s'\n", ev->host, ev->sessions[0]);
        break;
    case SSHM_TAB_OPEN:
        g_tab_open = true;
        fprintf(stderr, "[ev] TAB_OPEN host %d tab %d\n", ev->host, ev->tab);
        break;
    case SSHM_EOF:
        fprintf(stderr, "[ev] EOF host %d tab %d\n", ev->host, ev->tab);
        break;
    case SSHM_DATA:
        fprintf(stderr, "[dbg] DATA host=%d tab=%d len=%d term=%p feed=%d\n",
                ev->host, ev->tab, ev->data_len, (void *)g_term,
                (ev->host == g_host && ev->tab == 0 && g_term) ? 1 : 0);
        {
            static FILE *df = NULL;
            if (!df) df = fopen("/home/froqstar/.hermes/cache/scratch/ssh_data.bin", "wb");
            if (df) fwrite(ev->data, 1, (size_t)ev->data_len, df);
        }
        if (ev->host == g_host && ev->tab == 0 && g_term) {
            term_feed(g_term, ev->data, ev->data_len);
        }
        accum_append(ev->data, ev->data_len);
        if (g_marker[0] && !g_got_marker &&
            memmem(g_accum, (size_t)g_accum_len, g_marker, strlen(g_marker))) {
            g_got_marker = true;
            fprintf(stderr, "[ev] marker '%s' found\n", g_marker);
        }
        break;
    }
}

static void drain_events(void)
{
    sshm_ev_t ev;
    while (sshm_next_event(&ev, 0)) {
        handle_event(&ev);
    }
}

/* ---------- SDL keyboard -> terminal bytes ---------- */
/* Returns bytes to send (0 = none / handled as scroll). */
#ifndef SIM_NO_SDL
static int map_key(SDL_Keycode sym, SDL_Keymod mod, uint8_t *out, term_t *term)
{
    bool shift = (mod & KMOD_SHIFT) != 0;
    bool ctrl = (mod & KMOD_CTRL) != 0;

    /* Scroll keys (mirror firmware kbd.c: Shift+arrows/PgUp/PgDn). */
    if (shift) {
        int rows = term_rows(term);
        switch (sym) {
        case SDLK_UP:    term_scroll(term, -1); return 0;
        case SDLK_DOWN:  term_scroll(term, +1); return 0;
        case SDLK_PAGEUP:  term_scroll(term, -rows); return 0;
        case SDLK_PAGEDOWN:  term_scroll(term, +rows); return 0;
        default: break;
        }
    }

    if (ctrl) {
        /* Ctrl+letter -> control byte (letter & 0x1f). */
        if (sym >= SDLK_a && sym <= SDLK_z) {
            out[0] = (uint8_t)(sym - SDLK_a + 1);
            return 1;
        }
        switch (sym) {
        case SDLK_SPACE: out[0] = 0; return 1; /* Ctrl-Space = NUL */
        default: break;
        }
    }

    switch (sym) {
    case SDLK_RETURN: case SDLK_KP_ENTER: out[0] = '\r'; return 1;
    case SDLK_BACKSPACE: out[0] = 0x7f; return 1;
    case SDLK_TAB: out[0] = '\t'; return 1;
    case SDLK_ESCAPE: out[0] = 0x1b; return 1;
    case SDLK_UP: memcpy(out, "\x1b[A", 3); return 3;
    case SDLK_DOWN: memcpy(out, "\x1b[B", 3); return 3;
    case SDLK_RIGHT: memcpy(out, "\x1b[C", 3); return 3;
    case SDLK_LEFT: memcpy(out, "\x1b[D", 3); return 3;
    case SDLK_HOME: memcpy(out, "\x1b[H", 3); return 3;
    case SDLK_END: memcpy(out, "\x1b[F", 3); return 3;
    case SDLK_PAGEUP: memcpy(out, "\x1b[5~", 4); return 4;
    case SDLK_PAGEDOWN: memcpy(out, "\x1b[6~", 4); return 4;
    case SDLK_INSERT: memcpy(out, "\x1b[2~", 4); return 4;
    case SDLK_DELETE: memcpy(out, "\x1b[3~", 4); return 4;
    default: break;
    }

    if (sym >= 0x20 && sym <= 0x7e) {
        out[0] = (uint8_t)sym;
        return 1;
    }
    return 0;
}
#endif /* SIM_NO_SDL */

int main(int argc, char **argv)
{
    const char *png_path = NULL;
    bool selftest = false;
    int host_idx = 0;
    const char *session = "sim";
    int cols = 128, rows = 31;
    int font_px = 16;
    int seconds = 0;
    const char *feed_text = NULL;
    const char *cmd_run = NULL;

    static struct option opts[] = {
        {"png", required_argument, 0, 'p'},
        {"selftest", no_argument, 0, 't'},
        {"host", required_argument, 0, 'H'},
        {"session", required_argument, 0, 's'},
        {"cols", required_argument, 0, 'c'},
        {"rows", required_argument, 0, 'r'},
        {"font", required_argument, 0, 'f'},
        {"seconds", required_argument, 0, 'S'},
        {"feed", required_argument, 0, 'F'},
        {"cmd", required_argument, 0, 'C'},
        {0, 0, 0, 0},
    };
    int o, idx = 0;
    while ((o = getopt_long(argc, argv, "p:tH:s:c:r:f:S:", opts, &idx)) != -1) {
        switch (o) {
        case 'p': png_path = optarg; break;
        case 't': selftest = true; break;
        case 'H': host_idx = atoi(optarg); break;
        case 's': session = optarg; break;
        case 'c': cols = atoi(optarg); break;
        case 'r': rows = atoi(optarg); break;
        case 'f': font_px = atoi(optarg); break;
        case 'S': seconds = atoi(optarg); break;
        case 'F': feed_text = optarg; break;
        case 'C': cmd_run = optarg; break;
        default: break;
        }
    }
    g_host = host_idx;
    g_sess_name = session;

    /* Register the sim host — mirrors ml.c filling the runtime host list
     * from the tailnet peer table on the device. */
    ssh_host_t sim_host = {
        .name = SIM_HOST_NAME,
        .addr = SIM_HOST_ADDR,
        .port = SIM_HOST_PORT,
        .user = SIM_HOST_USER,
    };
    sshm_set_hosts(&sim_host, 1);

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    const ssh_host_t *hc = sshm_host_get(host_idx);
    if (!hc || !hc->name[0]) {
        fprintf(stderr, "host %d not configured\n", host_idx);
        return 2;
    }
    fprintf(stderr, "sim: host %d = %s@%s:%d session=%s %dx%d font=%d\n",
            host_idx, hc->user, hc->addr, hc->port, session, cols, rows, font_px);

    /* LVGL offscreen display */
    lv_init();
    g_fb = malloc((size_t)SCREEN_W * SCREEN_H * 4);
    if (!g_fb) { fprintf(stderr, "oom fb\n"); return 1; }
    g_disp = lv_display_create(SCREEN_W, SCREEN_H);
    lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(g_disp, g_fb, NULL, (size_t)SCREEN_W * SCREEN_H * 4,
                           LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(g_disp, flush_cb);

    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_size(screen, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    const lv_font_t *font = (font_px == 12) ? &font_spleen12 : &font_spleen16;
    g_term = term_create(screen, cols, rows, font);
    if (!g_term) { fprintf(stderr, "term_create failed\n"); return 1; }

    /* Direct terminal feed test (bypasses SSH) */
    if (feed_text) {
        term_feed(g_term, (const uint8_t *)feed_text, (int)strlen(feed_text));
        fprintf(stderr, "feed: injected %zu bytes directly into terminal\n", strlen(feed_text));
    }

    /* SSH */
    sshm_init();
    if (!feed_text) {
        sshm_open_tab(host_idx, 0, session, cols, rows, true);
    }

    /* SDL window (windowed mode only; SIM_NO_SDL builds run headless) */
    bool windowed = (png_path == NULL && !selftest);
#ifndef SIM_NO_SDL
    SDL_Window *win = NULL;
    SDL_Renderer *ren = NULL;
    SDL_Texture *tex = NULL;
    if (windowed) {
        if (SDL_Init(SDL_INIT_VIDEO) == 0) {
            win = SDL_CreateWindow("cyberdeck sim", SDL_WINDOWPOS_CENTERED,
                                   SDL_WINDOWPOS_CENTERED, SCREEN_W, SCREEN_H, 0);
            if (win) {
                ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
                tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888,
                                        SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
            }
        }
        if (!win) {
            fprintf(stderr, "sim: no SDL window (%s); running offscreen\n",
                    SDL_GetError());
            windowed = false;
        }
    }
#endif

    int64_t t0 = esp_timer_get_time();
    long frames = 0;
    bool png_done = false;
    int64_t selftest_deadline = selftest ? (t0 + 15000000) : 0; /* 15 s cap */

    while (g_running) {
        /* windowed input */
#ifndef SIM_NO_SDL
        if (windowed && win) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_QUIT) { g_running = false; break; }
                if (e.type == SDL_KEYDOWN) {
                    uint8_t buf[8];
                    int n = map_key(e.key.keysym.sym, e.key.keysym.mod, buf, g_term);
                    if (n > 0) sshm_send_input(host_idx, 0, buf, n);
                }
            }
        }
#endif

        drain_events();

        /* selftest: once the tab is open, run `echo MARKER` */
        static bool selftest_done = false;
        static int64_t linger_until = 0;
        if (selftest && !selftest_done && g_tab_open) {
            static bool sent = false;
            if (!sent && linger_until == 0) {
                sent = true;
                snprintf(g_marker, sizeof(g_marker), "SIM_MARKER_%d", (int)(frames & 0xffff));
                char cmd[128];
                snprintf(cmd, sizeof(cmd), "echo %s\r", g_marker);
                sshm_send_input(host_idx, 0, (const uint8_t *)cmd, (int)strlen(cmd));
                fprintf(stderr, "selftest: sent '%s'\n", cmd);
            }
            if (g_got_marker) {
                /* kill round-trip: kill the session, re-list, assert it is
                 * gone (exercises sshm_kill_session end to end) */
                static bool kill_sent = false, list_sent = false;
                if (!kill_sent) {
                    kill_sent = true;
                    sshm_kill_session(host_idx, session);
                    fprintf(stderr, "selftest: kill sent for '%s'\n", session);
                } else if (g_got_killed && !list_sent) {
                    list_sent = true;
                    sshm_list_sessions(host_idx);
                    fprintf(stderr, "selftest: re-listing\n");
                } else if (g_kill_checked) {
                    bool ok = !g_kill_found;
                    if (png_path && linger_until == 0) {
                        /* let the terminal render, then snapshot */
                        linger_until = esp_timer_get_time() + 1000000;
                    } else if (!png_path || esp_timer_get_time() > linger_until) {
                        if (png_path) {
                            dump_ppm(png_path);
                        }
                        fprintf(stderr, "selftest: %s (echo round-trip + kill '%s': %s)\n",
                                ok ? "PASS" : "FAIL", session,
                                ok ? "session gone from ls" : "session STILL in ls");
                        selftest_done = true;
                        g_running = false;
                    }
                }
            } else if (esp_timer_get_time() > selftest_deadline) {
                fprintf(stderr, "selftest: FAIL (no output)\n");
                selftest_done = true;
                g_running = false;
            }
        }

        /* --cmd: send a command, let output settle, then snapshot */
        static bool cmd_done = false;
        static int64_t cmd_send_at = 0;
        static int64_t cmd_snap_at = 0;
        if (cmd_run && !cmd_done && g_tab_open) {
            if (cmd_send_at == 0) {
                cmd_send_at = esp_timer_get_time();
                char buf[256];
                snprintf(buf, sizeof(buf), "%s\r", cmd_run);
                sshm_send_input(host_idx, 0, (const uint8_t *)buf, (int)strlen(buf));
                fprintf(stderr, "cmd: sent '%s'\n", cmd_run);
                cmd_snap_at = cmd_send_at + 3000000; /* settle 3 s */
            } else if (esp_timer_get_time() > cmd_snap_at) {
                if (g_term) term_debug(g_term);
                lv_refr_now(g_disp); /* force a synchronous full refresh into g_fb */
                if (g_term) term_debug(g_term);
                if (png_path) dump_ppm(png_path);
                fprintf(stderr, "cmd: done (snapshot)\n");
                cmd_done = true;
                g_running = false;
            }
        }

        lv_timer_handler();
        frames++;

#ifndef SIM_NO_SDL
        if (windowed && tex) {
            SDL_UpdateTexture(tex, NULL, g_fb, SCREEN_W * 4);
            SDL_RenderClear(ren);
            SDL_RenderCopy(ren, tex, NULL, NULL);
            SDL_RenderPresent(ren);
        }
#endif

        if (png_path && !png_done && !selftest && !cmd_run && frames >= 40) {
            dump_ppm(png_path);
            png_done = true;
            g_running = false;
            break;
        }

        if (seconds > 0 && (esp_timer_get_time() - t0) > (int64_t)seconds * 1000000) {
            g_running = false;
        }

        usleep(16000); /* ~60 fps */
    }

    fprintf(stderr, "sim: exit (frames=%ld)\n", frames);
    return 0;
}