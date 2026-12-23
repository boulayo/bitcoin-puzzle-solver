/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* campaigns.c - campaign lock and the 'list' command. */
#include "campaigns.h"
#include "campaign.h"
#include "platform.h"
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <time.h>
#include <unistd.h>

int campaign_lock(const char *dir)
{
    char p[4200];
    snprintf(p, sizeof p, "%s/lock", dir);
    int fd = pz_open_rw(p, true);
    if (fd < 0) pz_die("cannot open %s: %s", p, strerror(errno));
    int rc = -1, err = 0;
    /* campaign_is_running() of a concurrent 'list' takes a shared lock for an instant: retry briefly before concluding
     * that another instance is really running (a real one keeps the lock for its whole life) */
    for (int attempt = 0; attempt < 6; attempt++) {
        rc = pz_lock_try(fd, true);
        err = errno;
        if (rc != 1) break;
        pz_sleep(0.04);
    }
    if (rc == 1) {
        char buf[32] = {0};
        i64 n = pz_pread(fd, buf, sizeof buf - 1, 0);
        if (n < 0) buf[0] = 0;
        for (char *c = buf; *c; c++) if (*c == '\n' || *c == '\r') *c = 0;
        pz_die("the campaign in %s is already running%s%s%s: stop it first (Ctrl-C), or use another name (-c)", dir, buf[0] ? " (PID " : "", buf[0] ? buf : "", buf[0] ? ")" : "");
    }
    if (rc != 0) {
        /* e.g. a filesystem without lock support: do not refuse to work, but say that the protection is missing */
        pz_log(PZ_LOG_WARN, "cannot lock %s (%s): there is no guarantee that another instance is not working on the same campaign", p, strerror(err));
        return fd;
    }
    if (pz_fd_truncate(fd, 0) == 0) {
        char pid[32];
        int n = snprintf(pid, sizeof pid, "%d\n", pz_getpid());
        if (pz_pwrite(fd, pid, (size_t)n, 0) < 0) { /* informational only */ }
    }
    return fd;
}

/* True when some process currently holds the campaign lock. */
static bool campaign_is_running(const char *dir)
{
    char p[4200];
    snprintf(p, sizeof p, "%s/lock", dir);
    int fd = pz_open_read(p);
    if (fd < 0) return false;
    bool running = pz_lock_try(fd, false) == 1;
    close(fd);
    return running;
}

/* Extracts a scalar from status.json ("key": value); strings come back without quotes. */
static bool json_get(const char *text, const char *key, char *out, size_t n)
{
    char pat[80];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = pz_kv_find(text, pat, ':', PZ_KV_ANYWHERE);
    if (!p) return false;
    while (*p == ' ') p++;
    if (*p == '"') p++;
    size_t i = 0;
    while (*p && *p != '"' && *p != ',' && *p != '\n' && i + 1 < n) out[i++] = *p++;
    out[i] = 0;
    return true;
}

typedef struct {
    char *name;
    int puzzle;
    const char *mode;
    char state[32], frac[40], rate[40], eta[64], upd[16];
    char err[220];
    bool bad;
} row_t;

static int cmp_rows(const void *a, const void *b) { return strcmp(((const row_t *)a)->name, ((const row_t *)b)->name); }

const char *campaign_shown_state(const char *written, bool found, bool running)
{
    /* the files say "RUNNING" until the next write: if nobody holds the lock the process died without a final report; and a key is found
     * only when FOUND.txt has it */
    if (found) return "FOUND";
    if (running) return "RUNNING";
    return !strcmp(written, "RUNNING") || !strcmp(written, "FOUND") ? "STOPPED" : written;
}

/* "now", "35s ago", "12m ago", "5h ago", "12d ago": the age of a report, in the largest whole unit */
static void fmt_age_short(double secs, char *buf, size_t n)
{
    static const struct { double len; char unit; } u[] = {{86400, 'd'}, {3600, 'h'}, {60, 'm'}, {1, 's'}};
    for (size_t i = 0; i < sizeof u / sizeof *u; i++)
        if (secs >= 2 && secs >= u[i].len) { snprintf(buf, n, "%.0f%c ago", floor(secs / u[i].len), u[i].unit); return; }
    snprintf(buf, n, "now");                            /* the times compared have a resolution of one second */
}

static void fill_row(row_t *w, const char *base, time_t now)
{
    char dir[1100], p[1200];
    snprintf(dir, sizeof dir, "%s/%s", base, w->name);
    snprintf(p, sizeof p, "%s/campaign.conf", dir);
    campaign_cfg c;
    if (cfg_load(&c, p, w->err, sizeof w->err) != 0) { w->bad = true; return; }
    w->puzzle = c.puzzle;
    w->mode = mode_name(c.mode);
    campaign_state(dir, w->state, sizeof w->state);
    const bool done = !strcmp(w->state, "FOUND") || !strcmp(w->state, "COMPLETED");   /* STOPPED keeps the last speed, which TIME LEFT uses */
    pz_strlcpy(w->frac, "-", sizeof w->frac);
    pz_strlcpy(w->rate, "-", sizeof w->rate);
    pz_strlcpy(w->eta, "-", sizeof w->eta);
    pz_strlcpy(w->upd, "-", sizeof w->upd);
    snprintf(p, sizeof p, "%s/status.json", dir);
    char *js = pz_read_own_file(p, NULL);
    if (!js) return;
    char v[64];
    if (json_get(js, "fraction", v, sizeof v)) pz_fmt_percent(atof(v), w->frac, sizeof w->frac);
    if (!done && json_get(js, "rate_per_second", v, sizeof v) && atof(v) > 0) {
        char b[32];
        snprintf(w->rate, sizeof w->rate, "%s/s", pz_fmt_si(atof(v), b, sizeof b));
    }
    if (!done && json_get(js, "eta_seconds_50", v, sizeof v) && strcmp(v, "null") != 0) pz_fmt_duration(atof(v), w->eta, sizeof w->eta);
    if (json_get(js, "updated_unix", v, sizeof v)) fmt_age_short((double)now - atof(v), w->upd, sizeof w->upd);
    free(js);
}

bool campaign_status_get(const char *dir, const char *key, char *out, size_t n)
{
    char p[4200];
    snprintf(p, sizeof p, "%s/status.json", dir);
    char *js = pz_read_own_file(p, NULL);
    const bool ok = js && json_get(js, key, out, n);
    free(js);
    return ok;
}

char *campaign_state(const char *dir, char *out, size_t n)
{
    char p[4200], v[64] = "NEW";
    snprintf(p, sizeof p, "%s/status.json", dir);
    char *js = pz_read_own_file(p, NULL);
    if (js) json_get(js, "state", v, sizeof v);
    free(js);
    snprintf(p, sizeof p, "%s/FOUND.txt", dir);
    pz_strlcpy(out, campaign_shown_state(v, access(p, F_OK) == 0, campaign_is_running(dir)), n);
    return out;
}

char *campaign_report(const char *dir)
{
    char p[4200];
    snprintf(p, sizeof p, "%s/report.txt", dir);
    char *t = pz_read_own_file(p, NULL);
    if (!t) return NULL;
    /* only the value of the State: line is corrected; the rest is what the campaign wrote */
    static const char key[] = "State:";
    char *line = strncmp(t, key, sizeof key - 1) == 0 ? t : strstr(t, "\nState:");
    if (!line) return t;
    if (line != t) line++;
    char *val = line + sizeof key - 1;
    while (*val == ' ') val++;
    char *end = val;
    while (*end && *end != '\n' && *end != '\r') end++;
    char written[32];
    pz_strlcpy(written, val, sizeof written);
    if ((size_t)(end - val) < sizeof written) written[end - val] = 0;
    snprintf(p, sizeof p, "%s/FOUND.txt", dir);
    const char *shown = campaign_shown_state(written, access(p, F_OK) == 0, campaign_is_running(dir));
    if (!strcmp(shown, written)) return t;
    const size_t head = (size_t)(val - t), tail = strlen(end);
    char *out = pz_xmalloc(head + strlen(shown) + tail + 1);
    memcpy(out, t, head);
    strcpy(out + head, shown);
    strcpy(out + head + strlen(shown), end);
    free(t);
    return out;
}

int campaigns_list(const char *base)
{
    DIR *d = opendir(base);
    if (!d) {
        pz_printf_wrap(stdout, 2, "No campaigns: the folder %s does not exist.\n", base);
        return 0;
    }
    row_t *rows = NULL;
    int nc = 0, cap = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char p[1500];
        snprintf(p, sizeof p, "%s/%s/campaign.conf", base, e->d_name);
        if (access(p, F_OK) != 0) continue;
        if (nc == cap) {
            cap = cap ? cap * 2 : 32;
            rows = pz_xrealloc(rows, (size_t)cap * sizeof *rows);
        }
        memset(&rows[nc], 0, sizeof rows[nc]);
        rows[nc].name = pz_xstrdup(e->d_name);
        nc++;
    }
    closedir(d);
    if (nc == 0) {
        pz_printf_wrap(stdout, 2, "No campaigns in %s.\n", base);
        free(rows);
        return 0;
    }
    qsort(rows, (size_t)nc, sizeof *rows, cmp_rows);
    time_t now = time(NULL);
    int wn = 4, ws = 5, wf = 8, wr = 5, we = 10, wu = 7;   /* column widths: header text, grown to the longest cell */
    for (int i = 0; i < nc; i++) {
        fill_row(&rows[i], base, now);
        if (rows[i].bad) continue;
        int l;
        if ((l = (int)strlen(rows[i].name)) > wn) wn = l;
        if ((l = (int)strlen(rows[i].state)) > ws) ws = l;
        if ((l = (int)strlen(rows[i].frac)) > wf) wf = l;
        if ((l = (int)strlen(rows[i].rate)) > wr) wr = l;
        if ((l = (int)strlen(rows[i].eta)) > we) we = l;
        if ((l = (int)strlen(rows[i].upd)) > wu) wu = l;
    }
    /* the table fits PZ_LINE_MAX - 1 columns: a name too long for what the other columns leave gets a line of its own, above its row */
    const int room = PZ_LINE_MAX - 1 - (19 + ws + wf + wr + we + wu);
    if (wn > room) wn = room;
    printf("%-*s %3s  %-8s %-*s %*s %*s %*s %s\n", wn, "NAME", "N", "MODE", ws, "STATE", wf, "PROGRESS", wr, "SPEED", we, "LEFT (50%)", "UPDATED");
    bool stopped = false;
    for (int i = 0; i < nc; i++) {
        const row_t *w = &rows[i];
        if (!w->bad && !strcmp(w->state, "STOPPED")) stopped = true;
        const bool own_line = (int)strlen(w->name) > wn;
        if (own_line) printf("%s\n", w->name);
        if (w->bad) pz_printf_wrap(stdout, wn + 2, "%-*s  (unreadable configuration: %s)\n", wn, own_line ? "" : w->name, w->err);
        else {
            char pz[16] = "-";                                         /* a custom target has no puzzle */
            if (w->puzzle) snprintf(pz, sizeof pz, "%d", w->puzzle);
            printf("%-*s %3s  %-8s %-*s %*s %*s %*s %s\n", wn, own_line ? "" : w->name, pz, w->mode, ws, w->state, wf, w->frac, wr, w->rate, we, w->eta, w->upd);
        }
        free(w->name);
    }
    free(rows);
    if (stopped) {
        const bool other = strcmp(base, "campaigns") != 0;         /* the default folder of hunt */
        printf("\nTo resume one:\n  pzsolve hunt -c NAME%s%s\n", other ? " -d " : "", other ? base : "");
    }
    return nc;
}
