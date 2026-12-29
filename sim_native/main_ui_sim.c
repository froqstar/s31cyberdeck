/* Headless render harness for the real firmware ui.c: offscreen LVGL
 * display, stubbed peripherals (uistub). Wizard states are driven by stub
 * state + injected keypad events; each run renders one state to a PPM.
 *
 * Examples:
 *   --png p1.ppm                      first boot -> page 1 (empty fields)
 *   --png p2.ppm --prov deck,secret   identity stored -> page 2 (wifi form)
 *   --png p3.ppm --prov deck,secret --wifi   page 2 connected -> page 3 QR
 *   --png p3j.ppm --prov deck,secret --wifi --joined   page 3 joined state
 *   --png flow.ppm --type deck,secret --wifi   types page 1, clicks Next,
 *                                              then wifi comes up -> page 3
 *
 * Lock screen (boot with a device password stored, prov complete):
 *   --png lock.ppm --prov deck,secret --paired        lock screen, grey ring + one lit segment
 *   --png locktype.ppm ... --unlock type              typed password (segment jumped)
 *   --png lockwrong.ppm ... --unlock wrong            wrong+Enter -> field cleared
 *   --png unlocked.ppm ... --unlock correct           correct+Enter -> normal UI
 *
 * Normal UI (post-wizard/lock) overlays:
 *   --png dd.ppm ... --dd                     host dropdown (hint if no peers)
 *   --png ddh.ppm ... --hosts a,b,c --dd      host dropdown with fake peers
 *   --png dds.ppm --ddsess a,b,c              tmux session picker (delete btns)
 *   --png dck.ppm --ddsess a,b --ddsesskill b kill-confirm panel
 *   --png key.ppm ... --sshkey                SSH public-key panel
 *
 * Split-view hero render (two demo tabs, no SSH; content fed from capture
 * files — see ui_sim_split_demo in ui.c):
 *   --png hero.ppm --hosts a,b --split s0,s1 --feed0 fastfetch.bin --feed1 btop.bin
 *
 * Per-tab font size (needs --split for a tab): steps the selected tab's font
 * one size per step and dumps /tmp/opencode/fontstepNN.ppm for each:
 *   --png base.ppm --split s0 --fontstep 4
 *
 * Close-fallback regression: split demo (alpha|beta) + gamma added to pane 0,
 * all fed, then the shown pane-0 tab (gamma) is closed — pane 0 must show the
 * fallback tab's content (alpha), not a black pane:
 *   --png fb.ppm --prov deck,secret --closefallback
 *
 * Re-lock regression: unlock (--unlock correct), then ui_lock_show() as on
 * wake-from-sleep — the ring must start EMPTY (no segment left over from the
 * unlock session):
 *   --png relock.ppm --prov deck,secret --paired --unlock correct --relock
 *
 * Single-view tabs (no split; content fed per tab): the active-view outline
 * must wrap the terminal + the selected tab in one continuous line:
 *   --png single.ppm --tabs alpha,beta,gamma
 *
 * Session restore (--restore, needs --hosts): seed the tab log (2 tmux tabs
 * on an online host, 1 shell tab on another, 1 tab on an offline host), mark
 * the host list changed; ui_task's restore path must reopen exactly the 3
 * online-host tabs in pane 0 (offline entry stays logged, no tab).
 *   --png r.ppm --hosts froqcentre,deck2 --prov deck,secret --paired --restore
 *
 * Scrollback (add-tab-scrollback): one tab fed 4 viewport pages of LINE-nnnn,
 * then the ring/overlay contract is checked in-sim (PASS/FAIL on stderr, ring
 * dump on stdout for FIFO grep): capture at 2 pages, partial-region + alt-screen
 * exclusion, PgUp open/page, typing resumes live, End/Home jumps, empty-ring
 * no-op. --png renders the overlay at the oldest page:
 *   --png sb.ppm --scrollback
 */
#include <getopt.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "display.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "kbd.h"
#include "lvgl.h"

#include "prov.h"
#include "sess.h"
#include "sshmgr.h"
#include "stub.h"
#include "term.h"
#include "ui.h"

#define SCREEN_W 1024
#define SCREEN_H 600

static uint8_t *g_fb = NULL; /* XRGB8888 */
static lv_display_t *g_disp = NULL;

static void flush_cb(lv_display_t *d, const lv_area_t *area, uint8_t *px_map)
{
    (void)area; (void)px_map;
    /* FULL render mode draws straight into g_fb; signal ready or LVGL
     * considers the buffer busy and stops after the first frame. */
    lv_display_flush_ready(d);
}

static void dump_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", path);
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
    fprintf(stderr, "wrote %s\n", path);
}

/* One keypad event into the queue the kbd indev reads. */
static void send_key(uint32_t code)
{
    QueueHandle_t q = kbd_key_queue();
    if (q) {
        xQueueSend(q, &code, 0);
    }
}

/* Scrollback test bookkeeping (--scrollback). */
static int sb_pass = 0, sb_fail = 0;
static bool sb_png = false; /* overlay shot taken inside the test; skip final */
#define SBCHK(cond, name)                                                       \
    do {                                                                         \
        if (cond) {                                                              \
            sb_pass++;                                                           \
            fprintf(stderr, "PASS %s\n", name);                                  \
        } else {                                                                 \
            sb_fail++;                                                           \
            fprintf(stderr, "FAIL %s\n", name);                                  \
        }                                                                        \
    } while (0)

/* LVGL tick from the monotonic clock (ms). The device gets its tick from
 * the LVGL adapter; nothing calls lv_tick_inc() in the sim. */
static uint32_t sim_tick_cb(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Feed a capture file into demo tab `idx` (split-view hero renders). */
static void feed_file(const char *path, int idx)
{
    if (!path) {
        return;
    }
    term_t *t = ui_sim_tab_term(idx);
    if (!t) {
        fprintf(stderr, "feed: no tab %d\n", idx);
        return;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "feed: cannot open %s\n", path);
        return;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) {
        fclose(f);
        return;
    }
    uint8_t *buf = malloc((size_t)n);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return;
    }
    fclose(f);
    if (lvgl_display_lock(100)) {
        /* feed in small bursts: exposes VT parser state that does not
         * survive across term_feed calls (deck feeds in arbitrary chunks) */
        for (long off = 0; off < n; off += 137) {
            long m = n - off < 137 ? n - off : 137;
            term_feed(t, buf + off, (int)m);
        }
        lvgl_display_unlock();
    }
    free(buf);
}

int main(int argc, char **argv)
{
    const char *png = NULL;
    const char *prov_arg = NULL;
    const char *type_arg = NULL;
    const char *unlock_mode = NULL;
    const char *hosts_arg = NULL;
    const char *split_arg = NULL;
    const char *ddsess_arg = NULL;   /* comma-separated tmux session names */
    const char *ddsesskill = NULL;   /* open the kill-confirm for this name */
    const char *feed0 = NULL, *feed1 = NULL;
    const char *grid0 = NULL; /* "128x36": force tab 0's grid before feeding */
    const char *grid1 = NULL; /* same for tab 1 */
    const char *tabs_arg = NULL; /* "a,b,c": single-view tabs in pane 0 */
    const char *steps_file = NULL; /* hex-per-line cursor/redraw repro */
    const char *steps_out = "/tmp/opencode/kbdstep";
    int fontstep = 0; /* step the selected tab's font N times, PPM each step */
    bool closefallback = false;
    bool relock = false;
    bool scrollback = false;
    bool restore = false;
    bool restore_sent = false;
    bool dump0 = false;
    bool paired = false, wifi = false, joined = false, no_pair = false, sshkey = false;
    bool show_dd = false;
    int seconds = 6;
    static struct option opts[] = {
        {"png",     required_argument, 0, 'p'},
        {"seconds", required_argument, 0, 'S'},
        {"prov",    required_argument, 0, 'v'},
        {"type",    required_argument, 0, 't'},
        {"unlock",  required_argument, 0, 'u'},
        {"hosts",   required_argument, 0, 'e'},
        {"paired",  no_argument,       0, 'd'},
        {"wifi",    no_argument,       0, 'w'},
        {"joined",  no_argument,       0, 'j'},
        {"no-pair", no_argument,       0, 'n'},
        {"sshkey",  no_argument,       0, 'k'},
        {"dd",      no_argument,       0, 'D'},
        {"ddsess",  required_argument, 0, 'J'},
        {"ddsesskill", required_argument, 0, 'L'},
        {"split",   required_argument, 0, 's'},
        {"feed0",   required_argument, 0, 'f'},
        {"feed1",   required_argument, 0, 'g'},
        {"grid0",   required_argument, 0, 'G'},
        {"grid1",   required_argument, 0, 'H'},
        {"tabs",    required_argument, 0, 'T'},
        {"dump0",   no_argument,       0, 'X'},
        {"restore", no_argument,       0, 'Z'},
        {"steps",   required_argument, 0, 'i'},
        {"steps-out", required_argument, 0, 'I'},
        {"fontstep", required_argument, 0, 'F'},
        {"closefallback", no_argument, 0, 'Q'},
        {"relock", no_argument, 0, 'R'},
        {"scrollback", no_argument, 0, 'B'},
        {0, 0, 0, 0},
    };
    int o;
    while ((o = getopt_long(argc, argv, "p:S:v:t:u:dwjnke:Ds:J:L:f:g:G:H:T:X:i:I:F:QR:B", opts, NULL)) != -1) {
        switch (o) {
        case 'p': png = optarg; break;
        case 'S': seconds = atoi(optarg); break;
        case 'v': prov_arg = optarg; break;
        case 't': type_arg = optarg; break;
        case 'u': unlock_mode = optarg; break;
        case 'e': hosts_arg = optarg; break;
        case 'd': paired = true; break;
        case 'w': wifi = true; break;
        case 'j': joined = true; break;
        case 'n': no_pair = true; break;
        case 'k': sshkey = true; break;
        case 'D': show_dd = true; break;
        case 'J': ddsess_arg = optarg; break;
        case 'L': ddsesskill = optarg; break;
        case 's': split_arg = optarg; break;
        case 'f': feed0 = optarg; break;
        case 'g': feed1 = optarg; break;
        case 'G': grid0 = optarg; break;
        case 'H': grid1 = optarg; break;
        case 'T': tabs_arg = optarg; break;
        case 'Z': restore = true; break;
        case 'X': dump0 = true; break;
        case 'i': steps_file = optarg; break;
        case 'I': steps_out = optarg; break;
        case 'F': fontstep = atoi(optarg); break;
        case 'Q': closefallback = true; break;
        case 'R': relock = true; break;
        case 'B': scrollback = true; break;
        }
    }

    const char *prov_name = "", *prov_pw = "";
    if (prov_arg) {
        char *comma = strchr(prov_arg, ',');
        if (comma) {
            *comma = '\0';
            prov_name = prov_arg;
            prov_pw = comma + 1;
        } else {
            prov_name = prov_arg;
        }
    }
    uistub_set_prov(prov_name, prov_pw, paired);
    uistub_set_wifi(wifi);
    uistub_set_ml_connected(joined);
    uistub_set_pairing(!no_pair);

    lv_init();
    lv_tick_set_cb(sim_tick_cb);
    g_fb = malloc((size_t)SCREEN_W * SCREEN_H * 4);
    if (!g_fb) {
        fprintf(stderr, "oom\n");
        return 1;
    }
    g_disp = lv_display_create(SCREEN_W, SCREEN_H);
    lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(g_disp, g_fb, NULL, (size_t)SCREEN_W * SCREEN_H * 4,
                           LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(g_disp, flush_cb);

    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_size(screen, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x0a0a0a), 0);

    ui_init();
    fprintf(stderr, "prov active: %d\n", (int)ui_prov_active());
    if (!ui_prov_active()) {
        sshm_init(); /* main.c defers it while the wizard is up */
        if (hosts_arg) {
            /* Fake tailnet peers for the host-dropdown render. */
            ssh_host_t hs[SSHM_MAX_HOSTS];
            int hn = 0;
            for (const char *p = hosts_arg; *p && hn < SSHM_MAX_HOSTS;) {
                const char *comma = strchr(p, ',');
                size_t len = comma ? (size_t)(comma - p) : strlen(p);
                if (len > 0 && len < SSH_HOST_NAME_MAX) {
                    snprintf(hs[hn].name, sizeof(hs[hn].name), "%.*s", (int)len, p);
                    snprintf(hs[hn].addr, sizeof(hs[hn].addr), "100.64.0.%d", hn + 2);
                    hs[hn].port = 22;
                    snprintf(hs[hn].user, sizeof(hs[hn].user), "sim");
                    hn++;
                }
                if (!comma) {
                    break;
                }
                p = comma + 1;
            }
            sshm_set_hosts(hs, hn);
        }
        /* Overlay renders (--dd/--ddsess/--sshkey) and tab renders sit on
         * the normal UI: get past the lock screen (stored password) first,
         * like the steps path does. */
        if (((show_dd || ddsess_arg || sshkey || closefallback || tabs_arg ||
              split_arg || scrollback || restore) ||
             (prov_arg && !strchr(prov_arg, ','))) &&
            ui_lock_active()) {
            for (const char *p = prov_password(); *p; p++) {
                send_key((uint32_t)(unsigned char)*p);
            }
            send_key(LV_KEY_ENTER);
            for (int i = 0; i < 300 && ui_lock_active(); i++) {
                usleep(6000);
                lv_timer_handler();
            }
            fprintf(stderr, "lock after unlock keys: %d\n", (int)ui_lock_active());
        }
    }

    /* Cursor/redraw repro: each line = one hex-encoded VT feed into tab 0;
     * after each feed render + dump one PPM (diff consecutive frames to see
     * whether a pure cursor move repaints) + term state to stderr. */
    if (steps_file) {
        seconds = 0; /* skip the timed loop; steps are the whole run */
        /* Past the lock screen first (prov stored a password): type it +
         * Enter through the kbd queue, let the indev poll consume them. */
        if (prov_password()[0] != '\0') {
            for (const char *p = prov_password(); *p; p++) {
                send_key((uint32_t)(unsigned char)*p);
            }
            send_key(LV_KEY_ENTER);
            for (int i = 0; i < 300 && ui_lock_active(); i++) {
                usleep(6000);
                lv_timer_handler();
            }
            fprintf(stderr, "lock after unlock keys: %d\n", (int)ui_lock_active());
        }
        if (lvgl_display_lock(100)) {
            ui_sim_split_demo("main", "main");
            if (grid0) {
                int c, r;
                if (sscanf(grid0, "%dx%d", &c, &r) == 2) {
                    ui_sim_set_grid(0, c, r);
                }
            }
            lv_refr_now(g_disp); /* settle layout: term is 100% of termbox */
            lvgl_display_unlock();
        }
        term_t *t = ui_sim_tab_term(0);
        if (!t) {
            fprintf(stderr, "steps: no tab 0\n");
            return 1;
        }
        FILE *sf = fopen(steps_file, "r");
        if (!t || !sf) {
            fprintf(stderr, "steps: tab0=%p file=%s\n", (void *)t,
                    sf ? "ok" : "missing");
            return 1;
        }
        char line[512];
        int step = 0;
        while (fgets(line, sizeof line, sf)) {
            uint8_t buf[512];
            int n = 0;
            char *tok = strtok(line, " \t\r\n");
            while (tok && *tok != '#') {
                if (n < (int)sizeof buf) {
                    buf[n++] = (uint8_t)strtoul(tok, NULL, 16);
                }
                tok = strtok(NULL, " \t\r\n");
            }
            if (lvgl_display_lock(100)) {
                term_feed(t, buf, n);
                /* loop-style refresh: lv_timer_handler throttles to the
                 * refr period, so let the real-time tick advance */
                for (int i = 0; i < 8; i++) {
                    usleep(6000);
                    lv_timer_handler();
                }
                term_debug(t);
                char path[160];
                snprintf(path, sizeof path, "%s%02d.ppm", steps_out, step);
                dump_ppm(path);
                lvgl_display_unlock();
            }
            step++;
        }
        fclose(sf);
    }

    int64_t t0 = esp_timer_get_time();
    bool type_sent = false, wifi_set = false, unlock_sent = false, sshkey_sent = false;
    bool dd_sent = false;
    bool ddsess_sent = false, ddsesskill_sent = false;
    bool split_sent = false, feed_sent = false;
    bool fontstep_sent = false;
    bool closefb_sent = false;
    bool relock_sent = false;
    bool tabs_sent = false;
    bool sb_sent = false;
    for (;;) {
        double el = (double)(esp_timer_get_time() - t0) / 1e6;
        if (type_arg && !type_sent && el > 0.4) {
            /* Type into page 1 (focus starts on the device-name field),
             * comma = move to the next field, then click Next. */
            type_sent = true;
            for (const char *p = type_arg; *p; p++) {
                if (*p == ',') {
                    send_key(LV_KEY_NEXT);
                } else {
                    send_key((uint32_t)(unsigned char)*p);
                }
            }
            send_key(LV_KEY_NEXT); /* -> password field */
            send_key(LV_KEY_ENTER);
        }
        if (unlock_mode && !unlock_sent && el > 0.4) {
            /* Act on the lock screen: type/wrong/empty + Enter, or type only. */
            unlock_sent = true;
            if (strcmp(unlock_mode, "type") == 0) {
                for (const char *p = prov_password(); *p; p++) {
                    send_key((uint32_t)(unsigned char)*p);
                }
            } else {
                if (strcmp(unlock_mode, "correct") == 0) {
                    for (const char *p = prov_password(); *p; p++) {
                        send_key((uint32_t)(unsigned char)*p);
                    }
                } else if (strcmp(unlock_mode, "wrong") == 0) {
                    send_key('x'); /* wrong on purpose */
                }
                send_key(LV_KEY_ENTER);
            }
        }
        if (sshkey && !sshkey_sent && el > 1.0) {
            /* Open the SSH public-key panel over the normal UI. */
            sshkey_sent = true;
            if (lvgl_display_lock(100)) {
                ui_show_sshkey();
                lvgl_display_unlock();
            }
        }
        if (show_dd && !dd_sent && el > 1.0) {
            /* Open the host dropdown over the normal UI. */
            dd_sent = true;
            if (lvgl_display_lock(100)) {
                ui_show_host_dropdown();
                lvgl_display_unlock();
            }
        }
        if (ddsess_arg && !ddsess_sent && el > 1.0) {
            /* Open the tmux session picker (no SSH: names injected). */
            ddsess_sent = true;
            const char *names[SSHM_SESS_MAX];
            int nn = 0;
            char buf[256];
            snprintf(buf, sizeof buf, "%s", ddsess_arg);
            for (char *tok = strtok(buf, ","); tok && nn < SSHM_SESS_MAX;
                 tok = strtok(NULL, ",")) {
                names[nn++] = tok;
            }
            if (lvgl_display_lock(100)) {
                ui_sim_sessions(names, nn);
                lvgl_display_unlock();
            }
        }
        if (ddsesskill && !ddsesskill_sent && el > 1.2) {
            /* Kill-confirm panel over the picker (open it first if needed). */
            ddsesskill_sent = true;
            if (lvgl_display_lock(100)) {
                if (!ddsess_sent) {
                    const char *one[1] = {ddsesskill};
                    ui_sim_sessions(one, 1);
                }
                ui_sim_kill_confirm(ddsesskill);
                lvgl_display_unlock();
            }
        }
        if (split_arg && !split_sent && el > 0.8) {
            /* Split-view demo: two tabs, no SSH; content fed below. */
            split_sent = true;
            char s0[32] = "main", s1[32] = "main";
            const char *comma = strchr(split_arg, ',');
            if (comma) {
                size_t n = (size_t)(comma - split_arg);
                if (n > 0 && n < sizeof s0) {
                    snprintf(s0, sizeof s0, "%.*s", (int)n, split_arg);
                }
                snprintf(s1, sizeof s1, "%s", comma + 1);
            } else {
                snprintf(s0, sizeof s0, "%s", split_arg);
            }
            if (lvgl_display_lock(100)) {
                ui_sim_split_demo(s0, s1);
                lvgl_display_unlock();
            }
        }
        if ((feed0 || feed1) && !feed_sent && el > 1.2) {
            feed_sent = true;
            if (grid0) {
                int c, r;
                if (sscanf(grid0, "%dx%d", &c, &r) == 2) {
                    ui_sim_set_grid(0, c, r);
                    fprintf(stderr, "grid0 override: %dx%d\n", c, r);
                }
            }
            if (grid1) {
                int c, r;
                if (sscanf(grid1, "%dx%d", &c, &r) == 2) {
                    ui_sim_set_grid(1, c, r);
                    fprintf(stderr, "grid1 override: %dx%d\n", c, r);
                }
            }
            feed_file(feed0, 0);
            feed_file(feed1, 1);
            if (dump0) {
                term_dump_grid(ui_sim_tab_term(0));
            }
        }
        if (fontstep && !fontstep_sent && el > 1.4) {
            fontstep_sent = true;
            if (lvgl_display_lock(100)) {
                for (int k = 0; k < fontstep; k++) {
                    ui_sim_step_font(+1);
                    for (int i = 0; i < 8; i++) {
                        usleep(6000);
                        lv_timer_handler();
                    }
                    char path[160];
                    snprintf(path, sizeof(path), "/tmp/opencode/fontstep%02d.ppm", k);
                    dump_ppm(path);
                }
                lvgl_display_unlock();
            }
        }
        if (closefallback && !closefb_sent && el > 1.2) {
            /* Pane 0 gets alpha + gamma (gamma shown), pane 1 beta. Close the
             * shown pane-0 tab: pane 0 must fall back to alpha's content. */
            closefb_sent = true;
            if (lvgl_display_lock(100)) {
                ui_sim_split_demo("alpha", "beta");
                ui_sim_add_tab(0, "gamma");
                const char *content[3] = {
                    "CONTENT-OF-ALPHA\r\n",
                    "CONTENT-OF-BETA\r\n",
                    "CONTENT-OF-GAMMA\r\n",
                };
                for (int i = 0; i < 3; i++) {
                    term_t *t = ui_sim_tab_term(i);
                    if (t) {
                        term_feed(t, (const uint8_t *)content[i],
                                  (int)strlen(content[i]));
                    }
                }
                for (int i = 0; i < 8; i++) {
                    usleep(6000);
                    lv_timer_handler();
                }
                ui_sim_close_tab(2); /* the shown pane-0 tab */
                for (int i = 0; i < 8; i++) {
                    usleep(6000);
                    lv_timer_handler();
                }
                lvgl_display_unlock();
            }
        }
        if (tabs_arg && !tabs_sent && el > 1.2) {
            /* Single-view tabs (no split): each via the real add path in
             * pane 0, content fed directly; the last tab stays selected. */
            tabs_sent = true;
            if (lvgl_display_lock(100)) {
                char buf[256];
                snprintf(buf, sizeof buf, "%s", tabs_arg);
                int i = 0;
                for (char *tok = strtok(buf, ","); tok;
                     tok = strtok(NULL, ",")) {
                    ui_sim_add_tab(0, tok);
                    term_t *t = ui_sim_tab_term(i);
                    if (t) {
                        char content[64];
                        int m = snprintf(content, sizeof content,
                                         "CONTENT-OF-%s\r\n", tok);
                        term_feed(t, (const uint8_t *)content, m);
                    }
                    i++;
                }
                for (int k = 0; k < 8; k++) {
                    usleep(6000);
                    lv_timer_handler();
                }
                lvgl_display_unlock();
            }
        }
        if (restore && !restore_sent && el > 1.2) {
            /* Session restore (sess.h): seed the tab log, trigger a host-list
             * change; the ui task must reopen every online-host entry (flat,
             * pane 0) and leave the offline-host entry logged without a tab. */
            restore_sent = true;
            sess_add("froqcentre", "work", true, 18);
            sess_add("froqcentre", "build", true, 16);
            sess_add("deck2", "shell", false, 12);
            sess_add("offhost", "gone", true, 14); /* host not in list */
            uistub_mark_hosts_changed();
            for (int i = 0; i < 80; i++) { /* ui_task polls every 50 ms */
                usleep(6000);
                lv_timer_handler();
            }
            int n = 0;
            while (n < 8 && ui_sim_tab_term(n)) {
                n++;
            }
            bool ok = (n == 3);
            fprintf(stderr, "%s restore: %d tab(s) reopened (want 3)\n",
                    ok ? "PASS" : "FAIL", n);
        }
        if (scrollback && !sb_sent && el > 1.2) {
            /* Scrollback contract (openspec add-tab-scrollback): feed 4 pages,
             * check capture/FIFO/exclusions/overlay/resume. Ring dump goes to
             * stdout (grep for the FIFO bounds); PASS/FAIL to stderr. */
            sb_sent = true;
            if (lvgl_display_lock(100)) {
                ui_sim_add_tab(0, "sb");
                for (int k = 0; k < 8; k++) {
                    usleep(6000);
                    lv_timer_handler();
                }
                term_t *t = ui_sim_tab_term(0);
                int rows = term_rows(t);
                char line[64];
                for (int i = 1; i <= rows * 4; i++) {
                    int m = snprintf(line, sizeof line, "LINE-%04d\r\n", i);
                    term_feed(t, (const uint8_t *)line, m);
                }
                for (int k = 0; k < 8; k++) {
                    usleep(6000);
                    lv_timer_handler();
                }
                SBCHK(term_hist_depth(t) == rows * 2, "ring full at 2 pages");
                /* partial scroll region: repaints inside it are not history */
                int d0 = term_hist_depth(t);
                term_feed(t, (const uint8_t *)"\x1b[1;20r", 7);
                for (int i = 0; i < 40; i++) {
                    term_feed(t, (const uint8_t *)"\n", 1);
                }
                term_feed(t, (const uint8_t *)"\x1b[r", 3);
                SBCHK(term_hist_depth(t) == d0, "partial region excluded");
                /* alt screen: app redraws, not output history */
                term_feed(t, (const uint8_t *)"\x1b[?1049h", 8);
                for (int i = 0; i < 40; i++) {
                    term_feed(t, (const uint8_t *)"\n", 1);
                }
                term_feed(t, (const uint8_t *)"\x1b[?1049l", 8);
                SBCHK(term_hist_depth(t) == d0, "alt screen excluded");
                /* overlay: open at the NEWEST history page (not oldest —
                 * regression: the opening press used to also page up), one
                 * PgDn closes, page up reaches oldest, shot */
                ui_sim_scroll(-1, 1);
                SBCHK(term_hist_active(t), "PgUp opens overlay");
                SBCHK(term_hist_offset(t) == rows, "open lands on newest page");
                ui_sim_scroll(+1, 1);
                SBCHK(!term_hist_active(t), "one PgDn from newest closes");
                ui_sim_scroll(-1, 1);
                SBCHK(term_hist_offset(t) == rows, "reopen lands on newest page");
                ui_sim_scroll(-1, 1);
                SBCHK(term_hist_active(t) && term_hist_offset(t) == rows * 2,
                      "PgUp pages toward oldest");
                if (png) {
                    lv_refr_now(g_disp);
                    dump_ppm(png);
                    sb_png = true;
                }
                /* typing resumes live (real kbd_term_cb path) */
                kbd_term_cb_t tcb = uistub_get_term_cb();
                if (tcb) {
                    tcb((const uint8_t *)"q", 1);
                }
                SBCHK(!term_hist_active(t), "typing resumes live");
                /* End closes, Home opens at oldest */
                ui_sim_scroll(-1, 1);
                ui_sim_scroll(0, 3);
                SBCHK(!term_hist_active(t), "End closes overlay");
                ui_sim_scroll(0, 2);
                SBCHK(term_hist_active(t), "Home opens at oldest");
                ui_sim_scroll(0, 3);
                /* empty ring: PgUp is a no-op, not an overlay */
                ui_sim_add_tab(0, "sb2");
                term_t *t2 = ui_sim_tab_term(1);
                ui_sim_scroll(-1, 1);
                SBCHK(t2 && !term_hist_active(t2), "empty ring: PgUp no-op");
                fprintf(stderr, "--- ring dump (oldest first) ---\n");
                term_hist_dump(t);
                fprintf(stderr, "--- scrollback: %d pass, %d fail ---\n",
                        sb_pass, sb_fail);
                lvgl_display_unlock();
            }
        }
        if (relock && !relock_sent && el > 2.0) {
            /* Wake-from-sleep path: re-open the lock over the normal UI. */
            relock_sent = true;
            if (lvgl_display_lock(100)) {
                ui_lock_show();
                for (int i = 0; i < 8; i++) {
                    usleep(6000);
                    lv_timer_handler();
                }
                lvgl_display_unlock();
            }
        }
        if (wifi && !wifi_set && el > 1.5) {
            wifi_set = true;
            uistub_set_wifi(true); /* page 2 -> page 3 on the next poll */
        }
        if (el >= (double)seconds) {
            break;
        }
        /* Mirror the device: the render loop holds the LVGL lock, ui_task
         * mutations serialize against it. */
        if (lvgl_display_lock(100)) {
            lv_timer_handler();
            lvgl_display_unlock();
        }
        usleep(5000);
    }
    if (lvgl_display_lock(100)) {
        lv_refr_now(g_disp);
        lvgl_display_unlock();
    } /* force a synchronous refresh into g_fb */
    if (png && !sb_png) {
        dump_ppm(png);
    }
    fprintf(stderr, "prov store: name='%s' pw='%s'\n",
            prov_device_name(), prov_password());
    fprintf(stderr, "prov active: %d  lock active: %d\n",
            (int)ui_prov_active(), (int)ui_lock_active());
    return 0;
}