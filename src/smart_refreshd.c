#define _GNU_SOURCE
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DATA_DIR "/data/adb/smart_refresh_9rt"
#define CONFIG_PATH DATA_DIR "/config.conf"
#define APPS_PATH DATA_DIR "/apps.conf"
#define SOCK_PATH DATA_DIR "/ctl.sock"
#define PID_PATH DATA_DIR "/daemon.pid"
#define LOG_PATH DATA_DIR "/daemon.log"

#define BACKLIGHT_CUR "/sys/class/backlight/panel0-backlight/brightness"
#define BACKLIGHT_MAX "/sys/class/backlight/panel0-backlight/max_brightness"
#define DRM_DPMS_PATH "/sys/class/drm/card0-DSI-1/dpms"

#define SF_TX_SET_ACTIVE_MODE 1035U
#define MAX_PKG_LEN 128

#define BITS_PER_LONG (sizeof(unsigned long) * 8)
#define NBITS(x) ((((x) - 1) / BITS_PER_LONG) + 1)
#define TEST_BIT(bit, arr) (((arr[(bit) / BITS_PER_LONG]) >> ((bit) % BITS_PER_LONG)) & 1UL)

#ifndef INPUT_PROP_DIRECT
#define INPUT_PROP_DIRECT 0x01
#endif
#ifndef ABS_MT_POSITION_X
#define ABS_MT_POSITION_X 0x35
#endif
#ifndef ABS_MT_POSITION_Y
#define ABS_MT_POSITION_Y 0x36
#endif

typedef enum {
    POL_UNIVERSAL = -1,
    POL_AUTO = 0,
    POL_60 = 60,
    POL_120 = 120
} policy_t;

typedef struct {
    char pkg[MAX_PKG_LEN];
    policy_t policy;
} app_rule_t;

typedef struct {
    int enabled;
    policy_t universal_mode;
    int idle_timeout_ms;
    int screen_on_boost_ms;
    int low_brightness_guard;
    int brightness_threshold;
    int low_brightness_rate;
    int low_brightness_override_apps;
    int reapply_on_policy_drift;
} config_t;

/* Minimal libbinder_ndk ABI declarations loaded dynamically via dlopen */
typedef struct AIBinder AIBinder;
typedef struct AIBinder_Class AIBinder_Class;
typedef struct AParcel AParcel;
typedef int32_t binder_status_t;
typedef uint32_t transaction_code_t;
typedef uint32_t binder_flags_t;
typedef void* (*aibinder_create_t)(void*);
typedef void (*aibinder_destroy_t)(void*);
typedef binder_status_t (*aibinder_transact_t)(AIBinder*, transaction_code_t, const AParcel*, AParcel*);

typedef struct {
    void* handle;
    AIBinder* sf;
    AIBinder_Class* cls;
    AIBinder* (*checkService)(const char*);
    AIBinder_Class* (*classDefine)(const char*, aibinder_create_t, aibinder_destroy_t, aibinder_transact_t);
    int (*associateClass)(AIBinder*, const AIBinder_Class*);
    bool (*isAlive)(const AIBinder*);
    binder_status_t (*prepareTx)(AIBinder*, AParcel**);
    binder_status_t (*writeInt32)(AParcel*, int32_t);
    binder_status_t (*transact)(AIBinder*, transaction_code_t, AParcel**, AParcel**, binder_flags_t);
    void (*parcelDelete)(AParcel*);
    void (*decStrong)(AIBinder*);
} binder_ctx_t;

typedef struct {
    config_t cfg;
    app_rule_t* rules;
    size_t rule_count;
    size_t rule_cap;

    int mode_60_id;
    int mode_120_id;
    int max_brightness;
    int last_brightness;
    int64_t last_brightness_check_ms;
    bool low_brightness_guarded;

    char touch_path[64];
    int touch_fd;
    int timer_fd;
    int inotify_fd;
    int ctl_fd;
    int sig_fd;
    int epoll_fd;

    pid_t logcat_pid;
    int logcat_fd;
    char log_buf[4096];
    size_t log_len;
    int64_t next_logcat_retry_ms;

    bool screen_on;
    bool aod_showing;
    char current_pkg[MAX_PKG_LEN];
    policy_t effective_policy;

    int64_t active_until_ms;
    int64_t timer_armed_ms;
    int desired_hz;
    int applied_hz;
    int64_t last_apply_ms;
    int64_t drift_window_start_ms;
    int drift_retries;
    uint64_t switches_total;

    binder_ctx_t binder;
    bool running;
} daemon_state_t;

static FILE* g_log = NULL;

static int64_t now_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static void dlog(const char* fmt, ...) {
    if (!g_log) return;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm_now;
    localtime_r(&ts.tv_sec, &tm_now);
    fprintf(g_log, "%02d-%02d %02d:%02d:%02d.%03ld ",
            tm_now.tm_mon + 1, tm_now.tm_mday,
            tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec,
            ts.tv_nsec / 1000000L);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

static char* str_trim(char* s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

static const char* policy_to_str(policy_t p) {
    switch (p) {
        case POL_120: return "120";
        case POL_60: return "60";
        case POL_AUTO: return "auto";
        default: return "universal";
    }
}

static policy_t parse_policy(const char* s, policy_t fallback) {
    if (!s) return fallback;
    if (strcmp(s, "auto") == 0) return POL_AUTO;
    if (strcmp(s, "120") == 0) return POL_120;
    if (strcmp(s, "60") == 0) return POL_60;
    return fallback;
}

static bool read_file_str(const char* path, char* out, size_t out_sz) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t n = read(fd, out, out_sz - 1);
    close(fd);
    if (n <= 0) return false;
    out[n] = '\0';
    str_trim(out);
    return true;
}

static int read_file_int(const char* path, int fallback) {
    char buf[64];
    if (!read_file_str(path, buf, sizeof(buf))) return fallback;
    char* end = NULL;
    long v = strtol(buf, &end, 10);
    if (end == buf) return fallback;
    return (int)v;
}

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* ---------- Config & Per-App Rules ---------- */

static void set_default_config(config_t* c) {
    c->enabled = 1;
    c->universal_mode = POL_AUTO;
    c->idle_timeout_ms = 2500;
    c->screen_on_boost_ms = 2000;
    c->low_brightness_guard = 0;
    c->brightness_threshold = 600;
    c->low_brightness_rate = 60;
    c->low_brightness_override_apps = 0;
    c->reapply_on_policy_drift = 1;
}

static void load_config(daemon_state_t* st) {
    set_default_config(&st->cfg);
    FILE* f = fopen(CONFIG_PATH, "re");
    if (!f) return;

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char* hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char* k = str_trim(line);
        char* v = str_trim(eq + 1);
        if (!*k || !*v) continue;

        if (strcmp(k, "enabled") == 0) {
            st->cfg.enabled = atoi(v) ? 1 : 0;
        } else if (strcmp(k, "universal_mode") == 0) {
            st->cfg.universal_mode = parse_policy(v, POL_AUTO);
        } else if (strcmp(k, "idle_timeout_ms") == 0) {
            st->cfg.idle_timeout_ms = clamp_int(atoi(v), 500, 15000);
        } else if (strcmp(k, "screen_on_boost_ms") == 0) {
            st->cfg.screen_on_boost_ms = clamp_int(atoi(v), 0, 5000);
        } else if (strcmp(k, "low_brightness_guard") == 0) {
            st->cfg.low_brightness_guard = atoi(v) ? 1 : 0;
        } else if (strcmp(k, "brightness_threshold") == 0) {
            st->cfg.brightness_threshold = clamp_int(atoi(v), 0, st->max_brightness);
        } else if (strcmp(k, "low_brightness_rate") == 0) {
            st->cfg.low_brightness_rate = (atoi(v) == 120) ? 120 : 60;
        } else if (strcmp(k, "low_brightness_override_apps") == 0) {
            st->cfg.low_brightness_override_apps = atoi(v) ? 1 : 0;
        } else if (strcmp(k, "reapply_on_policy_drift") == 0) {
            st->cfg.reapply_on_policy_drift = atoi(v) ? 1 : 0;
        }
    }
    fclose(f);
}

static void load_app_rules(daemon_state_t* st) {
    st->rule_count = 0;
    FILE* f = fopen(APPS_PATH, "re");
    if (!f) return;

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char* hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char* pkg = str_trim(line);
        char* val = str_trim(eq + 1);
        policy_t p = parse_policy(val, POL_UNIVERSAL);
        if (!*pkg || p == POL_UNIVERSAL) continue;

        /* Update existing entry if duplicated */
        bool updated = false;
        for (size_t i = 0; i < st->rule_count; i++) {
            if (strcmp(st->rules[i].pkg, pkg) == 0) {
                st->rules[i].policy = p;
                updated = true;
                break;
            }
        }
        if (updated) continue;

        if (st->rule_count == st->rule_cap) {
            size_t new_cap = st->rule_cap ? st->rule_cap * 2 : 32;
            app_rule_t* nr = realloc(st->rules, new_cap * sizeof(app_rule_t));
            if (!nr) break;
            st->rules = nr;
            st->rule_cap = new_cap;
        }
        snprintf(st->rules[st->rule_count].pkg, MAX_PKG_LEN, "%s", pkg);
        st->rules[st->rule_count].policy = p;
        st->rule_count++;
    }
    fclose(f);
}

static policy_t lookup_app_policy(const daemon_state_t* st, const char* pkg) {
    if (!pkg || !*pkg) return POL_UNIVERSAL;
    for (size_t i = 0; i < st->rule_count; i++) {
        if (strcmp(st->rules[i].pkg, pkg) == 0) {
            return st->rules[i].policy;
        }
    }
    return POL_UNIVERSAL;
}

/* ---------- Binder Client for SurfaceFlinger ---------- */

static void* dummy_create(void* arg) { return arg; }
static void dummy_destroy(void* arg) { (void)arg; }
static binder_status_t dummy_transact(AIBinder* b, transaction_code_t c, const AParcel* in, AParcel* out) {
    (void)b; (void)c; (void)in; (void)out;
    return -38;
}

static bool binder_init(binder_ctx_t* ctx) {
    if (ctx->handle) return true;
    ctx->handle = dlopen("/system/lib64/libbinder_ndk.so", RTLD_NOW);
    if (!ctx->handle) {
        dlog("dlopen libbinder_ndk failed: %s", dlerror());
        return false;
    }
    ctx->checkService = dlsym(ctx->handle, "AServiceManager_checkService");
    ctx->classDefine = dlsym(ctx->handle, "AIBinder_Class_define");
    ctx->associateClass = dlsym(ctx->handle, "AIBinder_associateClass");
    ctx->isAlive = dlsym(ctx->handle, "AIBinder_isAlive");
    ctx->prepareTx = dlsym(ctx->handle, "AIBinder_prepareTransaction");
    ctx->writeInt32 = dlsym(ctx->handle, "AParcel_writeInt32");
    ctx->transact = dlsym(ctx->handle, "AIBinder_transact");
    ctx->parcelDelete = dlsym(ctx->handle, "AParcel_delete");
    ctx->decStrong = dlsym(ctx->handle, "AIBinder_decStrong");

    if (!ctx->checkService || !ctx->classDefine || !ctx->associateClass ||
        !ctx->isAlive || !ctx->prepareTx || !ctx->writeInt32 ||
        !ctx->transact || !ctx->parcelDelete || !ctx->decStrong) {
        dlog("missing libbinder_ndk symbols");
        dlclose(ctx->handle);
        memset(ctx, 0, sizeof(*ctx));
        return false;
    }

    ctx->cls = ctx->classDefine("android.ui.ISurfaceComposer", dummy_create, dummy_destroy, dummy_transact);
    return ctx->cls != NULL;
}

static bool binder_ensure_sf(binder_ctx_t* ctx) {
    if (!binder_init(ctx)) return false;
    if (ctx->sf && ctx->isAlive(ctx->sf)) return true;
    if (ctx->sf) {
        ctx->decStrong(ctx->sf);
        ctx->sf = NULL;
    }
    ctx->sf = ctx->checkService("SurfaceFlinger");
    if (!ctx->sf) return false;
    ctx->associateClass(ctx->sf, ctx->cls);
    return true;
}

static bool sf_set_mode_fallback(int mode_id) {
    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        char mode_str[16];
        snprintf(mode_str, sizeof(mode_str), "%d", mode_id);
        execl("/system/bin/service", "service", "call", "SurfaceFlinger", "1035", "i32", mode_str, (char*)NULL);
        _exit(127);
    }
    if (pid < 0) return false;
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool sf_set_mode_id(daemon_state_t* st, int mode_id) {
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!binder_ensure_sf(&st->binder)) break;
        AParcel* in = NULL;
        AParcel* out = NULL;
        binder_status_t r = st->binder.prepareTx(st->binder.sf, &in);
        if (r == 0 && in) {
            st->binder.writeInt32(in, mode_id);
            r = st->binder.transact(st->binder.sf, SF_TX_SET_ACTIVE_MODE, &in, &out, 0);
            if (out) st->binder.parcelDelete(out);
            if (r == 0) return true;
        }
        if (st->binder.sf) {
            st->binder.decStrong(st->binder.sf);
            st->binder.sf = NULL;
        }
    }
    dlog("binder transact failed for mode %d, using service fallback", mode_id);
    return sf_set_mode_fallback(mode_id);
}

/* ---------- Hardware Discovery & Initial Sync ---------- */

static bool discover_hw_modes(daemon_state_t* st) {
    st->mode_60_id = -1;
    st->mode_120_id = -1;

    FILE* fp = popen("dumpsys SurfaceFlinger", "re");
    if (!fp) return false;

    char line[512];
    bool in_modes = false;
    while (fgets(line, sizeof(line), fp)) {
        if (!in_modes) {
            if (strstr(line, "displayModes=")) {
                in_modes = true;
            }
            continue;
        }
        const char* id_p = strstr(line, "{id=");
        const char* fps_p = strstr(line, "vsyncRate=");
        if (!id_p || !fps_p) {
            if (st->mode_60_id >= 0 && st->mode_120_id >= 0) break;
            if (strstr(line, "displayManagerPolicy=") || strstr(line, "activeMode=")) {
                in_modes = false;
            }
            continue;
        }
        int id = atoi(id_p + 4);
        double fps = strtod(fps_p + 10, NULL);
        /* Strictly accept native hardware 60 Hz and 120 Hz steps only */
        if (fps >= 59.0 && fps <= 61.0 && st->mode_60_id < 0) {
            st->mode_60_id = id;
        } else if (fps >= 119.0 && fps <= 121.0 && st->mode_120_id < 0) {
            st->mode_120_id = id;
        }
        if (st->mode_60_id >= 0 && st->mode_120_id >= 0) break;
    }
    pclose(fp);
    return st->mode_60_id >= 0 && st->mode_120_id >= 0;
}

static bool open_touch_device(daemon_state_t* st) {
    if (st->touch_fd >= 0) {
        epoll_ctl(st->epoll_fd, EPOLL_CTL_DEL, st->touch_fd, NULL);
        close(st->touch_fd);
        st->touch_fd = -1;
    }

    int best_score = -1;
    char best_path[64] = {0};

    for (int i = 0; i < 32; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;

        unsigned long ev_bits[NBITS(EV_MAX)] = {0};
        unsigned long abs_bits[NBITS(ABS_MAX)] = {0};
        unsigned long prop_bits[NBITS(INPUT_PROP_MAX)] = {0};
        char name[128] = {0};

        if (ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) >= 0 &&
            TEST_BIT(EV_ABS, ev_bits) &&
            ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs_bits)), abs_bits) >= 0 &&
            TEST_BIT(ABS_MT_POSITION_X, abs_bits) &&
            TEST_BIT(ABS_MT_POSITION_Y, abs_bits)) {
            int score = 1;
            if (ioctl(fd, EVIOCGPROP(sizeof(prop_bits)), prop_bits) >= 0 &&
                TEST_BIT(INPUT_PROP_DIRECT, prop_bits)) {
                score += 10;
            }
            if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0) {
                for (char* p = name; *p; p++) *p = (char)tolower((unsigned char)*p);
                if (strstr(name, "touch")) score += 5;
            }
            if (score > best_score) {
                best_score = score;
                snprintf(best_path, sizeof(best_path), "%s", path);
            }
        }
        close(fd);
    }

    if (best_score < 0) return false;

    int fd = open(best_path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;

    struct epoll_event ev = {.events = EPOLLIN, .data.fd = fd};
    if (epoll_ctl(st->epoll_fd, EPOLL_CTL_ADD, fd, &ev) < 0) {
        close(fd);
        return false;
    }

    st->touch_fd = fd;
    snprintf(st->touch_path, sizeof(st->touch_path), "%s", best_path);
    return true;
}

static bool extract_pkg_from_component(const char* comp, char* out, size_t out_sz) {
    if (!comp) return false;
    while (*comp && isspace((unsigned char)*comp)) comp++;
    const char* slash = strchr(comp, '/');
    size_t len = slash ? (size_t)(slash - comp) : strcspn(comp, " ,]}\r\n");
    if (len == 0 || len >= out_sz) return false;
    /* Basic package sanity: alphanumeric, '.', '_', '-' */
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)comp[i];
        if (!isalnum(ch) && ch != '.' && ch != '_' && ch != '-') return false;
    }
    memcpy(out, comp, len);
    out[len] = '\0';
    return true;
}

static void sync_initial_state(daemon_state_t* st) {
    /* Screen / AOD state */
    char dpms[32] = {0};
    bool dpms_on = read_file_str(DRM_DPMS_PATH, dpms, sizeof(dpms)) && strcmp(dpms, "On") == 0;
    st->screen_on = dpms_on;
    st->aod_showing = false;

    FILE* fp = popen("dumpsys display", "re");
    if (fp) {
        char line[512];
        while (fgets(line, sizeof(line), fp)) {
            char* s = strstr(line, "Display State=");
            if (s) {
                s += 14;
                if (strncmp(s, "ON", 2) == 0 && !isalnum((unsigned char)s[2])) {
                    st->screen_on = true;
                    st->aod_showing = false;
                } else if (strncmp(s, "DOZE", 4) == 0) {
                    st->screen_on = false;
                    st->aod_showing = true;
                } else {
                    st->screen_on = false;
                    st->aod_showing = false;
                }
                break;
            }
        }
        pclose(fp);
    }

    /* Foreground package */
    fp = popen("dumpsys activity activities", "re");
    if (fp) {
        char line[512];
        while (fgets(line, sizeof(line), fp)) {
            if (!strstr(line, "ResumedActivity:") && !strstr(line, "topResumedActivity=")) continue;
            char* u0 = strstr(line, " u0 ");
            if (!u0) continue;
            char pkg[MAX_PKG_LEN];
            if (extract_pkg_from_component(u0 + 4, pkg, sizeof(pkg))) {
                snprintf(st->current_pkg, sizeof(st->current_pkg), "%s", pkg);
                break;
            }
        }
        pclose(fp);
    }
}

/* ---------- Core Policy Evaluation ---------- */

static void arm_idle_timer(daemon_state_t* st, int64_t deadline_ms) {
    if (st->timer_armed_ms == deadline_ms) return;
    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    if (deadline_ms > 0) {
        int64_t diff = deadline_ms - now_mono_ms();
        if (diff < 1) diff = 1;
        its.it_value.tv_sec = diff / 1000LL;
        its.it_value.tv_nsec = (diff % 1000LL) * 1000000LL;
    }
    if (timerfd_settime(st->timer_fd, 0, &its, NULL) == 0) {
        st->timer_armed_ms = deadline_ms;
    }
}

static void evaluate_and_apply(daemon_state_t* st, bool force_reapply) {
    if (!st->cfg.enabled) {
        arm_idle_timer(st, 0);
        st->low_brightness_guarded = false;
        st->desired_hz = -1;
        st->applied_hz = -1;
        return;
    }
    if (!st->screen_on || st->aod_showing) {
        arm_idle_timer(st, 0);
        st->low_brightness_guarded = false;
        return;
    }

    policy_t app_pol = lookup_app_policy(st, st->current_pkg);
    policy_t eff = (app_pol != POL_UNIVERSAL) ? app_pol : st->cfg.universal_mode;
    st->effective_policy = eff;

    int64_t now = now_mono_ms();
    int target_hz = 60;
    int64_t next_timer = 0;

    if (eff == POL_120) {
        target_hz = 120;
    } else if (eff == POL_60) {
        target_hz = 60;
    } else {
        target_hz = (now < st->active_until_ms) ? 120 : 60;
        if (target_hz == 120) {
            next_timer = st->active_until_ms;
        }
    }

    st->low_brightness_guarded = false;
    if (st->cfg.low_brightness_guard) {
        int cur_bl = read_file_int(BACKLIGHT_CUR, -1);
        st->last_brightness_check_ms = now;
        if (cur_bl >= 0) st->last_brightness = cur_bl;
        if (cur_bl > 0 && cur_bl <= st->cfg.brightness_threshold) {
            if (eff == POL_AUTO || st->cfg.low_brightness_override_apps) {
                target_hz = st->cfg.low_brightness_rate;
                st->low_brightness_guarded = true;
                next_timer = 0;
            }
        }
    }

    st->desired_hz = target_hz;
    arm_idle_timer(st, next_timer);

    if (target_hz != st->applied_hz || force_reapply) {
        int mode_id = (target_hz == 120) ? st->mode_120_id : st->mode_60_id;
        if (sf_set_mode_id(st, mode_id)) {
            if (target_hz != st->applied_hz) {
                st->switches_total++;
            }
            st->applied_hz = target_hz;
            st->last_apply_ms = now;
        }
    }
}

/* ---------- Logcat Event Watcher ---------- */

static void stop_logcat_watcher(daemon_state_t* st) {
    if (st->logcat_fd >= 0) {
        epoll_ctl(st->epoll_fd, EPOLL_CTL_DEL, st->logcat_fd, NULL);
        close(st->logcat_fd);
        st->logcat_fd = -1;
    }
    if (st->logcat_pid > 0) {
        kill(st->logcat_pid, SIGTERM);
        waitpid(st->logcat_pid, NULL, WNOHANG);
        st->logcat_pid = -1;
    }
    st->log_len = 0;
}

static bool start_logcat_watcher(daemon_state_t* st) {
    stop_logcat_watcher(st);

    int pipefd[2];
    if (pipe2(pipefd, O_NONBLOCK | O_CLOEXEC) < 0) return false;

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return false;
    }
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() == 1) _exit(0);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            if (devnull > 2) close(devnull);
        }
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[0]);
        close(pipefd[1]);

        struct timespec rt;
        struct tm tm_now;
        char since_ts[32] = "1";
        if (clock_gettime(CLOCK_REALTIME, &rt) == 0 && localtime_r(&rt.tv_sec, &tm_now)) {
            snprintf(since_ts, sizeof(since_ts), "%02d-%02d %02d:%02d:%02d.%03ld",
                     tm_now.tm_mon + 1, tm_now.tm_mday,
                     tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec,
                     rt.tv_nsec / 1000000L);
        }
        execl("/system/bin/logcat", "logcat",
              "-b", "events", "-b", "main",
              "-v", "brief", "-T", since_ts, "-s",
              "wm_set_resumed_activity:I",
              "power_screen_state:I",
              "wm_set_keyguard_shown:I",
              "RefreshRateSelector:I",
              (char*)NULL);
        _exit(127);
    }

    close(pipefd[1]);
    struct epoll_event ev = {.events = EPOLLIN, .data.fd = pipefd[0]};
    if (epoll_ctl(st->epoll_fd, EPOLL_CTL_ADD, pipefd[0], &ev) < 0) {
        close(pipefd[0]);
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        return false;
    }

    st->logcat_pid = pid;
    st->logcat_fd = pipefd[0];
    return true;
}

static void handle_logcat_line(daemon_state_t* st, char* line) {
    int64_t now = now_mono_ms();

    if (strstr(line, "wm_set_resumed_activity:")) {
        char* bracket = strchr(line, '[');
        if (!bracket) return;
        char* comma = strchr(bracket, ',');
        if (!comma) return;
        char pkg[MAX_PKG_LEN];
        if (extract_pkg_from_component(comma + 1, pkg, sizeof(pkg))) {
            if (strcmp(pkg, st->current_pkg) != 0) {
                snprintf(st->current_pkg, sizeof(st->current_pkg), "%s", pkg);
                if (st->screen_on && !st->aod_showing) {
                    int64_t boost = now + st->cfg.idle_timeout_ms;
                    if (boost > st->active_until_ms) st->active_until_ms = boost;
                }
                evaluate_and_apply(st, false);
            }
        }
        return;
    }

    if (strstr(line, "power_screen_state:")) {
        char* bracket = strchr(line, '[');
        if (!bracket) return;
        int state = atoi(bracket + 1);
        bool new_on = (state == 1);
        if (new_on != st->screen_on) {
            st->screen_on = new_on;
            if (new_on) {
                st->aod_showing = false;
                st->applied_hz = -1;
                if (st->cfg.screen_on_boost_ms > 0) {
                    int64_t boost = now + st->cfg.screen_on_boost_ms;
                    if (boost > st->active_until_ms) st->active_until_ms = boost;
                }
                evaluate_and_apply(st, true);
            } else {
                evaluate_and_apply(st, false);
            }
        }
        return;
    }

    if (strstr(line, "wm_set_keyguard_shown:")) {
        char* bracket = strchr(line, '[');
        if (!bracket) return;
        int disp = -1, kg = 0, aod = 0;
        if (sscanf(bracket + 1, "%d,%d,%d", &disp, &kg, &aod) == 3 && disp == 0) {
            bool new_aod = (aod != 0);
            if (new_aod != st->aod_showing) {
                st->aod_showing = new_aod;
                if (!new_aod && st->screen_on) {
                    st->applied_hz = -1;
                    evaluate_and_apply(st, true);
                } else {
                    evaluate_and_apply(st, false);
                }
            }
        }
        return;
    }

    if (st->cfg.reapply_on_policy_drift && strstr(line, "RefreshRateSelector:")) {
        char* cur = strstr(line, "Current:");
        if (!cur) return;
        char* def_p = strstr(cur, "defaultModeId=");
        if (!def_p) return;
        int obs_mode = atoi(def_p + 14);
        int obs_hz = (obs_mode == st->mode_120_id) ? 120 : ((obs_mode == st->mode_60_id) ? 60 : -1);
        if (obs_hz > 0 && st->cfg.enabled && st->screen_on && !st->aod_showing &&
            obs_hz != st->desired_hz && (now - st->last_apply_ms) > 120) {
            if (now - st->drift_window_start_ms > 1000) {
                st->drift_window_start_ms = now;
                st->drift_retries = 0;
            }
            if (st->drift_retries < 5) {
                st->drift_retries++;
                st->applied_hz = obs_hz;
                evaluate_and_apply(st, true);
            }
        }
    }
}

static void drain_logcat(daemon_state_t* st) {
    char buf[2048];
    while (st->logcat_fd >= 0) {
        ssize_t n = read(st->logcat_fd, buf, sizeof(buf));
        if (n > 0) {
            size_t copy = (size_t)n;
            if (st->log_len + copy >= sizeof(st->log_buf)) {
                st->log_len = 0;
                if (copy >= sizeof(st->log_buf)) copy = sizeof(st->log_buf) - 1;
            }
            memcpy(st->log_buf + st->log_len, buf, copy);
            st->log_len += copy;
            st->log_buf[st->log_len] = '\0';

            char* start = st->log_buf;
            char* nl = NULL;
            while ((nl = strchr(start, '\n')) != NULL) {
                *nl = '\0';
                handle_logcat_line(st, start);
                start = nl + 1;
            }
            size_t rem = strlen(start);
            if (rem > 0 && start != st->log_buf) {
                memmove(st->log_buf, start, rem);
            }
            st->log_len = rem;
        } else if (n == 0) {
            dlog("logcat stream ended; scheduling restart");
            stop_logcat_watcher(st);
            st->next_logcat_retry_ms = now_mono_ms() + 1000;
            break;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            stop_logcat_watcher(st);
            st->next_logcat_retry_ms = now_mono_ms() + 1000;
            break;
        }
    }
}

/* ---------- Touch, Inotify & Control Socket ---------- */

static void drain_touch(daemon_state_t* st) {
    struct input_event evs[64];
    bool saw_touch = false;

    while (st->touch_fd >= 0) {
        ssize_t n = read(st->touch_fd, evs, sizeof(evs));
        if (n > 0) {
            size_t cnt = (size_t)n / sizeof(struct input_event);
            for (size_t i = 0; i < cnt; i++) {
                if (evs[i].type == EV_ABS || evs[i].type == EV_KEY) {
                    saw_touch = true;
                }
            }
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            dlog("touch read error (%d), reopening device", errno);
            open_touch_device(st);
            break;
        }
    }

    if (!saw_touch || !st->cfg.enabled || !st->screen_on || st->aod_showing) return;

    int64_t now = now_mono_ms();
    st->active_until_ms = now + st->cfg.idle_timeout_ms;

    if (st->effective_policy == POL_AUTO && st->applied_hz != 120) {
        if (!st->low_brightness_guarded || (now - st->last_brightness_check_ms) >= 500) {
            evaluate_and_apply(st, false);
        }
    } else if (st->effective_policy == POL_AUTO && st->timer_armed_ms == 0 && st->desired_hz == 120) {
        arm_idle_timer(st, st->active_until_ms);
    }
}

static void drain_inotify(daemon_state_t* st) {
    char buf[1024] __attribute__((aligned(__alignof__(struct inotify_event))));
    bool reload_cfg = false;
    bool reload_apps = false;

    while (true) {
        ssize_t n = read(st->inotify_fd, buf, sizeof(buf));
        if (n <= 0) break;
        for (char* p = buf; p < buf + n;) {
            struct inotify_event* ev = (struct inotify_event*)p;
            if (ev->len > 0) {
                if (strcmp(ev->name, "config.conf") == 0) reload_cfg = true;
                else if (strcmp(ev->name, "apps.conf") == 0) reload_apps = true;
            }
            p += sizeof(struct inotify_event) + ev->len;
        }
    }

    if (reload_cfg) load_config(st);
    if (reload_apps) load_app_rules(st);
    if (reload_cfg || reload_apps) {
        dlog("reloaded config/rules via inotify (enabled=%d univ=%s rules=%zu)",
             st->cfg.enabled, policy_to_str(st->cfg.universal_mode), st->rule_count);
        evaluate_and_apply(st, reload_cfg);
    }
}

static void handle_ctl_client(daemon_state_t* st) {
    int cfd = accept4(st->ctl_fd, NULL, NULL, SOCK_CLOEXEC);
    if (cfd < 0) return;

    char cmd[64] = {0};
    ssize_t n = read(cfd, cmd, sizeof(cmd) - 1);
    if (n > 0) {
        cmd[n] = '\0';
        char* c = str_trim(cmd);
        if (strcmp(c, "RELOAD") == 0) {
            load_config(st);
            load_app_rules(st);
            evaluate_and_apply(st, true);
            dprintf(cfd, "OK\n");
        } else if (strcmp(c, "SYNC") == 0) {
            sync_initial_state(st);
            evaluate_and_apply(st, true);
            dprintf(cfd, "OK\n");
        } else if (strcmp(c, "STOP") == 0) {
            dprintf(cfd, "OK\n");
            st->running = false;
        } else if (strcmp(c, "STATUS") == 0) {
            int bl = read_file_int(BACKLIGHT_CUR, st->last_brightness);
            if (bl >= 0) st->last_brightness = bl;
            dprintf(cfd,
                    "pid=%d\n"
                    "enabled=%d\n"
                    "universal_mode=%s\n"
                    "idle_timeout_ms=%d\n"
                    "screen_on_boost_ms=%d\n"
                    "low_brightness_guard=%d\n"
                    "brightness_threshold=%d\n"
                    "low_brightness_rate=%d\n"
                    "low_brightness_override_apps=%d\n"
                    "reapply_on_policy_drift=%d\n"
                    "mode_60_id=%d\n"
                    "mode_120_id=%d\n"
                    "touch_device=%s\n"
                    "screen_on=%d\n"
                    "aod_showing=%d\n"
                    "foreground_pkg=%s\n"
                    "effective_policy=%s\n"
                    "desired_hz=%d\n"
                    "applied_hz=%d\n"
                    "brightness=%d\n"
                    "max_brightness=%d\n"
                    "low_brightness_guarded=%d\n"
                    "rules_count=%zu\n"
                    "switches_total=%llu\n",
                    (int)getpid(),
                    st->cfg.enabled,
                    policy_to_str(st->cfg.universal_mode),
                    st->cfg.idle_timeout_ms,
                    st->cfg.screen_on_boost_ms,
                    st->cfg.low_brightness_guard,
                    st->cfg.brightness_threshold,
                    st->cfg.low_brightness_rate,
                    st->cfg.low_brightness_override_apps,
                    st->cfg.reapply_on_policy_drift,
                    st->mode_60_id,
                    st->mode_120_id,
                    st->touch_path[0] ? st->touch_path : "none",
                    st->screen_on ? 1 : 0,
                    st->aod_showing ? 1 : 0,
                    st->current_pkg[0] ? st->current_pkg : "unknown",
                    policy_to_str(st->effective_policy),
                    st->desired_hz,
                    st->applied_hz,
                    st->last_brightness,
                    st->max_brightness,
                    st->low_brightness_guarded ? 1 : 0,
                    st->rule_count,
                    (unsigned long long)st->switches_total);
        } else {
            dprintf(cfd, "ERR unknown command\n");
        }
    }
    close(cfd);
}

static int setup_ctl_socket(void) {
    unlink(SOCK_PATH);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", SOCK_PATH);

    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0 || listen(fd, 8) < 0) {
        close(fd);
        return -1;
    }
    chmod(SOCK_PATH, 0600);
    return fd;
}

static void write_pid_file(void) {
    FILE* f = fopen(PID_PATH, "we");
    if (f) {
        fprintf(f, "%d\n", (int)getpid());
        fclose(f);
    }
}

static void cleanup_daemon(daemon_state_t* st) {
    stop_logcat_watcher(st);
    if (st->touch_fd >= 0) close(st->touch_fd);
    if (st->timer_fd >= 0) close(st->timer_fd);
    if (st->inotify_fd >= 0) close(st->inotify_fd);
    if (st->ctl_fd >= 0) {
        close(st->ctl_fd);
        unlink(SOCK_PATH);
    }
    if (st->sig_fd >= 0) close(st->sig_fd);
    if (st->epoll_fd >= 0) close(st->epoll_fd);
    if (st->binder.sf) st->binder.decStrong(st->binder.sf);
    if (st->binder.handle) dlclose(st->binder.handle);
    free(st->rules);
    unlink(PID_PATH);
}

static void rotate_log_if_needed(void) {
    struct stat sb;
    if (stat(LOG_PATH, &sb) == 0 && sb.st_size > 262144) {
        rename(LOG_PATH, LOG_PATH ".old");
    }
}

static int run_ctl_client(const char* cmd) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 2;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", SOCK_PATH);

    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return 1;
    }

    size_t len = strlen(cmd);
    if (write(fd, cmd, len) != (ssize_t)len || write(fd, "\n", 1) != 1) {
        close(fd);
        return 3;
    }

    char buf[1024];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        fwrite(buf, 1, (size_t)n, stdout);
    }
    close(fd);
    return 0;
}

int main(int argc, char** argv) {
    if (argc >= 3 && strcmp(argv[1], "--ctl") == 0) {
        return run_ctl_client(argv[2]);
    }
    mkdir(DATA_DIR, 0700);
    rotate_log_if_needed();
    g_log = fopen(LOG_PATH, "ae");

    daemon_state_t st;
    memset(&st, 0, sizeof(st));
    st.touch_fd = -1;
    st.timer_fd = -1;
    st.inotify_fd = -1;
    st.ctl_fd = -1;
    st.sig_fd = -1;
    st.epoll_fd = -1;
    st.logcat_fd = -1;
    st.logcat_pid = -1;
    st.desired_hz = -1;
    st.applied_hz = -1;
    st.running = true;

    st.max_brightness = read_file_int(BACKLIGHT_MAX, 4095);
    if (st.max_brightness <= 0) st.max_brightness = 4095;
    st.last_brightness = read_file_int(BACKLIGHT_CUR, 0);

    if (!discover_hw_modes(&st)) {
        dlog("ERROR: failed to verify native 60Hz & 120Hz hardware modes from SurfaceFlinger");
        if (g_log) fclose(g_log);
        return 1;
    }
    dlog("verified hardware modes: 60Hz=id %d, 120Hz=id %d (max_brightness=%d)",
         st.mode_60_id, st.mode_120_id, st.max_brightness);

    load_config(&st);
    load_app_rules(&st);

    st.epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    st.timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    st.inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    st.ctl_fd = setup_ctl_socket();

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGHUP);
    sigaddset(&mask, SIGCHLD);
    sigprocmask(SIG_BLOCK, &mask, NULL);
    st.sig_fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);

    if (st.epoll_fd < 0 || st.timer_fd < 0 || st.inotify_fd < 0 || st.ctl_fd < 0 || st.sig_fd < 0) {
        dlog("ERROR: failed creating kernel fds");
        cleanup_daemon(&st);
        if (g_log) fclose(g_log);
        return 1;
    }

    inotify_add_watch(st.inotify_fd, DATA_DIR, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE);

    int fds[] = {st.timer_fd, st.inotify_fd, st.ctl_fd, st.sig_fd};
    for (size_t i = 0; i < sizeof(fds) / sizeof(fds[0]); i++) {
        struct epoll_event ev = {.events = EPOLLIN, .data.fd = fds[i]};
        epoll_ctl(st.epoll_fd, EPOLL_CTL_ADD, fds[i], &ev);
    }

    if (!open_touch_device(&st)) {
        dlog("WARNING: touchscreen input device not found yet; will retry");
    } else {
        dlog("using touchscreen input device %s", st.touch_path);
    }

    sync_initial_state(&st);
    if (st.screen_on && !st.aod_showing && st.cfg.screen_on_boost_ms > 0) {
        st.active_until_ms = now_mono_ms() + st.cfg.screen_on_boost_ms;
    }

    if (!start_logcat_watcher(&st)) {
        dlog("WARNING: failed starting logcat watcher; will retry");
        st.next_logcat_retry_ms = now_mono_ms() + 1000;
    }

    write_pid_file();
    evaluate_and_apply(&st, true);
    dlog("daemon ready (pkg=%s screen=%d aod=%d univ=%s rules=%zu)",
         st.current_pkg, st.screen_on, st.aod_showing,
         policy_to_str(st.cfg.universal_mode), st.rule_count);

    struct epoll_event events[16];
    while (st.running) {
        int wait_ms = -1;
        int64_t now = now_mono_ms();
        if (st.logcat_fd < 0 && st.next_logcat_retry_ms > 0) {
            int64_t d = st.next_logcat_retry_ms - now;
            wait_ms = d > 0 ? (int)d : 100;
        }
        if (st.touch_fd < 0) {
            if (wait_ms < 0 || wait_ms > 2000) wait_ms = 2000;
        }

        int nfds = epoll_wait(st.epoll_fd, events, 16, wait_ms);
        if (nfds < 0) {
            if (errno == EINTR) continue;
            break;
        }

        for (int i = 0; i < nfds; i++) {
            int fd = events[i].data.fd;
            if (fd == st.touch_fd) {
                drain_touch(&st);
            } else if (fd == st.timer_fd) {
                uint64_t expirations = 0;
                while (read(st.timer_fd, &expirations, sizeof(expirations)) > 0) {}
                st.timer_armed_ms = 0;
                evaluate_and_apply(&st, false);
            } else if (fd == st.logcat_fd) {
                drain_logcat(&st);
            } else if (fd == st.inotify_fd) {
                drain_inotify(&st);
            } else if (fd == st.ctl_fd) {
                handle_ctl_client(&st);
            } else if (fd == st.sig_fd) {
                struct signalfd_siginfo si;
                while (read(st.sig_fd, &si, sizeof(si)) == sizeof(si)) {
                    if (si.ssi_signo == SIGTERM || si.ssi_signo == SIGINT) {
                        st.running = false;
                    } else if (si.ssi_signo == SIGHUP) {
                        load_config(&st);
                        load_app_rules(&st);
                        evaluate_and_apply(&st, true);
                    } else if (si.ssi_signo == SIGCHLD) {
                        int wst = 0;
                        pid_t cpid;
                        while ((cpid = waitpid(-1, &wst, WNOHANG)) > 0) {
                            if (cpid == st.logcat_pid) {
                                dlog("logcat exited (status=%d), will restart", wst);
                                stop_logcat_watcher(&st);
                                st.next_logcat_retry_ms = now_mono_ms() + 1000;
                            }
                        }
                    }
                }
            }
        }

        if (!st.running) break;

        if (st.touch_fd < 0) {
            if (open_touch_device(&st)) {
                dlog("attached touchscreen device %s", st.touch_path);
            }
        }
        if (st.logcat_fd < 0 && st.next_logcat_retry_ms > 0 && now_mono_ms() >= st.next_logcat_retry_ms) {
            if (start_logcat_watcher(&st)) {
                dlog("restarted logcat watcher");
                st.next_logcat_retry_ms = 0;
                sync_initial_state(&st);
                evaluate_and_apply(&st, false);
            } else {
                st.next_logcat_retry_ms = now_mono_ms() + 2000;
            }
        }
    }

    dlog("daemon shutting down");
    cleanup_daemon(&st);
    if (g_log) fclose(g_log);
    return 0;
}
