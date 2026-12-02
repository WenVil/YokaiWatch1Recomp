// Guest address -> recompiled function lookup, and host (HLE) function registry.
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <setjmp.h>
#include <stdatomic.h>

#include "game_addresses.h"
#include "gamelib.h"
#include "hle.h"

typedef struct { const uint64_t *addrs; const GuestFn *fns; uint64_t count, lo, hi; } FnTable;
static FnTable tables[3];
static int ntables;

// HLE stubs live at fake addresses HLE_BASE + 16*i
#define MAX_HLE 4096
typedef struct { const char *name; HostFn fn; } HleSlot;
static HleSlot hle_slots[MAX_HLE];
static int hle_count;

// Overrides of recompiled guest functions (by address)
#define MAX_OVERRIDE 1024
static struct { uint64_t addr; HostFn fn; const char *name; } overrides[MAX_OVERRIDE];
static int override_count;

// Host implementations registered by name (runtime/hle/*.c fill this via HLE_FUNC)
typedef struct { const char *name; HostFn fn; } HleImpl;
#ifdef __APPLE__
extern const HleImpl __start_hle_impls[] __asm__("section$start$__DATA$__hle_impls");
extern const HleImpl __stop_hle_impls[] __asm__("section$end$__DATA$__hle_impls");
#elif defined(__linux__)
extern const HleImpl __start_hle_impls[], __stop_hle_impls[];  // (ELF: defined by the linker)
#else
// PE/COFF: the linker sorts .hle$a < .hle$m (entries, hle.h) < .hle$z by the text after '$'.
__attribute__((section(".hle$a"), used)) static const HleImpl __start_hle_impls[1];
__attribute__((section(".hle$z"), used)) static const HleImpl __stop_hle_impls[1];
#endif

HostFn hle_lookup_impl(const char *name) {
    const char *skip = getenv("LARECOMP_HLE_SKIP");  // debugging: disable HLE for names containing this
    if (skip && strstr(name, skip)) return NULL;
    const HleImpl *start = __start_hle_impls, *stop = __stop_hle_impls;
    __asm__("" : "+r"(start), "+r"(stop));  // separate objects: keep the compiler from reasoning about them
    for (const HleImpl *p = start; p < stop; p++)
        if (p->name && !strcmp(p->name, name)) return p->fn;
    return NULL;
}

static void hle_unimplemented(Cpu *c);

uint64_t hle_register(const char *name, HostFn fn) {
    for (int i = 0; i < hle_count; i++)
        if (!strcmp(hle_slots[i].name, name)) return HLE_BASE + 16ull * i;
    if (hle_count == MAX_HLE) FATAL("too many HLE stubs\n");
    hle_slots[hle_count].name = strdup(name);
    hle_slots[hle_count].fn = fn;
    return HLE_BASE + 16ull * hle_count++;
}

// (diagnostics) the host function behind an HLE stub address, NULL if pc isn't one
const char *hle_name_at(uint64_t pc) {
    if (pc < HLE_BASE || pc >= HLE_BASE + HLE_SIZE) return NULL;
    int i = (int)((pc - HLE_BASE) / 16);
    return i < hle_count ? hle_slots[i].name : NULL;
}

void hle_override(uint64_t addr, HostFn fn, const char *name) {
    if (override_count == MAX_OVERRIDE) FATAL("too many overrides\n");
    overrides[override_count].addr = addr;
    overrides[override_count].fn = fn;
    overrides[override_count].name = name;
    override_count++;
}

static __thread uint64_t unimpl_pc;
static int unimpl_counts[MAX_HLE];
static void hle_unimplemented(Cpu *c) {
    int i = (int)((unimpl_pc - HLE_BASE) / 16);
    if (unimpl_counts[i]++ < 3)
        LOG("[hle] UNIMPLEMENTED %s (x0=%llx x1=%llx lr=%llx) -> returning 0\n", hle_slots[i].name, c->x[0],
            c->x[1], c->x[30]);
    c->x[0] = 0;
}

uint64_t guest_sym(const char *name) {
    // small cache: callers pass string literals, so pointer identity is a good key
    static struct { const char *name; uint64_t addr; } cache[64];
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&m);
    for (int i = 0; i < 64 && cache[i].name; i++)
        if (cache[i].name == name) { uint64_t a = cache[i].addr; pthread_mutex_unlock(&m); return a; }
    pthread_mutex_unlock(&m);
    uint64_t a = loader_find_symbol(name);
    if (!a) FATAL("guest symbol %s not found\n", name);
    pthread_mutex_lock(&m);
    for (int i = 0; i < 64; i++) if (!cache[i].name) { cache[i].name = name; cache[i].addr = a; break; }
    pthread_mutex_unlock(&m);
    return a;
}

static uint64_t hle_next = HLE_HEAP;
RT_ON_RESET(hle_heap_reset) { hle_next = HLE_HEAP; }  // (guest memory, wiped by the reboot)

void *hle_alloc(uint64_t size) {
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&m);
    uint64_t a = hle_next;
    hle_next += (size + 63) & ~63ull;
    if (hle_next > HLE_HEAP + HLE_HEAP_SIZE) FATAL("HLE heap exhausted\n");
    pthread_mutex_unlock(&m);
    plat_commit(a, size);
    memset((void *)a, 0, size);
    return (void *)a;
}

void dispatch_init(void) {  // (after gamelib_load)
    const GameLibTables *g = gamelib_tables();
    uint64_t nm = *g->main_count, ns = *g->sdk_count;
    ntables = 0;
    if (nm > 0) {
        tables[ntables++] = (FnTable){g->main_addrs, g->main_fns, nm, g->main_addrs[0], g->main_addrs[nm - 1]};
    }
    if (ns > 0) {
        tables[ntables++] = (FnTable){g->sdk_addrs, g->sdk_fns, ns, g->sdk_addrs[0], g->sdk_addrs[ns - 1]};
    }
    if (g->subsdk0_count && *g->subsdk0_count > 0) {
        uint64_t nsub = *g->subsdk0_count;
        tables[ntables++] = (FnTable){g->subsdk0_addrs, g->subsdk0_fns, nsub, g->subsdk0_addrs[0], g->subsdk0_addrs[nsub - 1]};
    }
}

GuestFn dispatch_lookup(uint64_t addr) {
    for (int t = 0; t < ntables; t++) {
        FnTable *ft = &tables[t];
        if (addr < ft->lo || addr > ft->hi) continue;
        uint64_t lo = 0, hi = ft->count;
        while (lo < hi) {
            uint64_t mid = (lo + hi) / 2;
            if (ft->addrs[mid] < addr) lo = mid + 1;
            else hi = mid;
        }
        if (lo < ft->count && ft->addrs[lo] == addr) return ft->fns[lo];
    }
    return NULL;
}

// Small direct-mapped cache in front of the binary search
#define DCACHE 4096
static __thread struct { uint64_t addr; GuestFn fn; } dcache[DCACHE];

__attribute__((noinline)) static GuestFn dispatch_slow(Cpu *c) {
    uint64_t pc = c->pc;
    if (pc >= HLE_BASE && pc < HLE_BASE + HLE_SIZE) {
        rt_unwind_point();  // (HLE calls aren't cached below, so every one passes here: a reboot's safe point)
        int i = (int)((pc - HLE_BASE) / 16);
        if (i < hle_count) {
            if (hle_slots[i].fn) return hle_slots[i].fn;
            unimpl_pc = pc;
            return hle_unimplemented;
        }
    }
    for (int i = 0; i < override_count; i++)
        if (overrides[i].addr == pc) return overrides[i].fn;
    GuestFn f = dispatch_lookup(pc);
    if (!f) {
        uint64_t off;
        const char *s = loader_symbol_at(c->x[30], &off);
        FATAL("no function at %llx (lr=%llx %s+%llx)\n", pc, c->x[30], s ? s : "?", off);
    }
    unsigned h = (unsigned)(pc >> 2) & (DCACHE - 1);
    dcache[h].addr = pc;
    dcache[h].fn = f;
    return f;
}

// A cache miss / an HLE call: looked up, then tail-called. Kept out of rt_dispatch so the cached path needs no stack
// frame: with the lookup inlined, every guest indirect call saved and restored registers on the way through (it was
// 17% of the game thread's samples in Mabe on an M-series Mac, with the macOS TLS call).
__attribute__((noinline)) static void dispatch_miss(Cpu *c) {
    GuestFn f = dispatch_slow(c);
    __attribute__((musttail)) return f(c);
}

static __thread struct {
    jmp_buf *buf;
    uint64_t ret_pc;
} g_ft_jmp;

void *rt_get_ft_jmp(void) {
    return (void *)g_ft_jmp.buf;
}

void rt_push_ft_jmp_at(void *jb, uint64_t ret_pc) {
    g_ft_jmp.buf = (jmp_buf *)jb;
    g_ft_jmp.ret_pc = ret_pc;
}

void rt_pop_ft_jmp_at(void *prev, uint64_t prev_ret_pc) {
    g_ft_jmp.buf = (jmp_buf *)prev;
    g_ft_jmp.ret_pc = prev_ret_pc;
}

uint64_t rt_get_ft_jmp_ret(void) {
    return g_ft_jmp.ret_pc;
}

// Always tail-calls, so chains of indirect jumps don't grow the host stack.
void rt_dispatch(Cpu *c) {
    if (__builtin_expect(g_ft_jmp.buf != NULL && c->pc == g_ft_jmp.ret_pc, 0)) {
        static _Atomic int n_ft;
        if (atomic_fetch_add(&n_ft, 1) < 10)
            fprintf(stderr, "[freetype] caught raster overflow longjmp -> unwinding at 0x%llx\n",
                    (unsigned long long)g_ft_jmp.ret_pc);
        longjmp(*g_ft_jmp.buf, 1);
    }
    unsigned h = (unsigned)(c->pc >> 2) & (DCACHE - 1);
    if (__builtin_expect(dcache[h].addr == c->pc, 1)) {
        GuestFn f = dcache[h].fn;
        __attribute__((musttail)) return f(c);
    }
    __attribute__((musttail)) return dispatch_miss(c);
}

void guest_call(Cpu *c, uint64_t addr) {
    uint64_t lr = c->x[30];
    c->x[30] = 0;
    c->pc = addr;
    rt_dispatch(c);
    c->x[30] = lr;
}

// Host pc -> recompiled guest function containing it ("f_<addr>"), for hosts without symbol lookup.
static int cmp_host(const void *a, const void *b) {
    uint64_t x = ((const uint64_t *)a)[0], y = ((const uint64_t *)b)[0];
    return x < y ? -1 : x > y;
}
const char *rt_host_fn_name(uint64_t pc, uint64_t *offset) {
    static uint64_t (*byhost)[2];  // {host address, guest address}, sorted by host address
    static uint64_t n;
    static __thread char name[32];
    if (!byhost) {
        uint64_t total = 0, k = 0;
        for (int t = 0; t < ntables; t++) total += tables[t].count;
        uint64_t (*v)[2] = malloc(total * sizeof *v);
        if (!v) return NULL;
        for (int t = 0; t < ntables; t++)
            for (uint64_t i = 0; i < tables[t].count; i++) {
                v[k][0] = (uint64_t)(uintptr_t)tables[t].fns[i];
                v[k++][1] = tables[t].addrs[i];
            }
        qsort(v, k, sizeof *v, cmp_host);
        n = k;
        byhost = v;
    }
    uint64_t lo = 0, hi = n;  // last entry with host address <= pc
    while (lo < hi) {
        uint64_t mid = (lo + hi) / 2;
        if (byhost[mid][0] <= pc) lo = mid + 1;
        else hi = mid;
    }
    if (!lo || pc - byhost[lo - 1][0] > 0x100000) return NULL;
    snprintf(name, sizeof name, "f_%llx", (unsigned long long)byhost[lo - 1][1]);
    if (offset) *offset = pc - byhost[lo - 1][0];
    return name;
}

static const char *host_sym(uint64_t pc, uint64_t *offset) {
    // (game functions first: they live in lasgame.dll, which the OS lookup can only name as a whole)
    const char *s = rt_host_fn_name(pc, offset);
    return s ? s : plat_symbol(pc, offset);
}

void rt_fatal_trace(void) {
    fprintf(stderr, "host backtrace (guest functions are f_<addr>):\n");
    plat_print_backtrace();
    Cpu *c = kernel_current_cpu();
    if (c) {
        fprintf(stderr, "guest: sp=%llx lr=%llx\n", c->sp, c->x[30]);
        for (int i = 0; i < 31; i += 4)
            fprintf(stderr, "  x%-2d %016llx  x%-2d %016llx  x%-2d %016llx  x%-2d %016llx\n", i, c->x[i], i + 1,
                    c->x[i + 1], i + 2, c->x[i + 2], i + 3, c->x[i + 3]);
    }
    plat_fatal_notice();
    // our crash handler also catches SIGABRT: without this abort() re-entered it forever (a 5 GB log)
    signal(SIGABRT, SIG_DFL);
    abort();
}

extern bool gl_backend_effective_60fps(void);
extern bool yw1_cam60_fix_active(void);

static _Atomic uint64_t s_hits_cam60;
static _Atomic uint64_t s_hits_vc_analog;
static _Atomic uint64_t s_hits_vc_digital;
static _Atomic uint64_t s_hits_cam_pitch;
static _Atomic uint64_t s_hits_cam_yaw;
static _Atomic uint64_t s_hits_cmnd_run;
static _Atomic uint64_t s_hits_cmnd_skip;

enum { YW1_CMND_ACCUM_SLOTS = 16 };
typedef struct {
    uint64_t seq_ptr;
    uint64_t last_epoch;
    float accum;
} Yw1CmndSeqSlot;

static pthread_mutex_t s_cmnd_lock = PTHREAD_MUTEX_INITIALIZER;
static Yw1CmndSeqSlot s_cmnd_slots[YW1_CMND_ACCUM_SLOTS];
static uint64_t s_cmnd_epoch;

static inline bool yw1_guest_ptr_valid(uint64_t addr, uint64_t align_mask, uint64_t span) {
    return addr >= GUEST_LO && addr <= GUEST_HI - span && (addr & align_mask) == 0;
}

static inline float yw1_get_sreg(const Cpu *c, unsigned reg) {
    uint32_t bits = (uint32_t)(c->v[reg] & 0xffffffffu);
    union { uint32_t u; float f; } cvt = { .u = bits };
    return cvt.f;
}

static inline void yw1_set_sreg(Cpu *c, unsigned reg, float val) {
    union { uint32_t u; float f; } cvt = { .f = val };
    c->v[reg] = (c->v[reg] & ~((__uint128_t)0xffffffffu)) | (__uint128_t)cvt.u;
}

// Compute per-frame 30Hz normalization ratio from lxpCLoop::dt_out (1.0 -> 0.5x at 60 FPS, 2.0 -> 1.0x at 30Hz).
static float yw1_step_30hz(const GameAddrs *ga) {
    if (!ga || !ga->pacing_off || !ga->pacing_dt_out_off) return 0.5f;
    uint64_t pacing = MAIN_BASE + ga->pacing_off;
    if (!yw1_guest_ptr_valid(pacing, 7u, ga->pacing_dt_out_off + 4u)) return 0.5f;
    float dt60 = *(const volatile float *)(uintptr_t)(pacing + ga->pacing_dt_out_off);
    if (!(dt60 > 0.0f)) return 0.5f;
    float scale = dt60 * 0.5f;
    if (scale < 0.25f) scale = 0.25f;
    if (scale > 1.0f) scale = 1.0f;
    return scale;
}

static int yw1_scale_sreg_hook(Cpu *c, const GameAddrs *ga, unsigned reg,
                               _Atomic uint64_t *hits, atomic_flag *logged_once,
                               const char *tag, uint64_t site) {
    float scale = yw1_step_30hz(ga);
    yw1_set_sreg(c, reg, yw1_get_sreg(c, reg) * scale);
    atomic_fetch_add_explicit(hits, 1, memory_order_relaxed);
    if (!atomic_flag_test_and_set(logged_once)) {
        LOG("[true60-fix] %s normalization active (scale=%.3fx at 0x%llx)\n",
            tag, (double)scale, (unsigned long long)site);
    }
    return 0;
}

// Gate CMNDEVENT_s3 `.xq` VM step calls so 60 FPS advances the sequence clock at 30Hz while rendering at 60Hz.
static int yw1_cmnd_seq_gate(Cpu *c, const GameAddrs *ga, int idx, uint64_t site) {
    uint64_t seq = c->x[0];
    if (!seq) {
        atomic_fetch_add_explicit(&s_hits_cmnd_run, 1, memory_order_relaxed);
        return 0;
    }

    float step_30hz = yw1_step_30hz(ga);
    bool allow_step = true;

    pthread_mutex_lock(&s_cmnd_lock);
    uint64_t epoch = ++s_cmnd_epoch;
    int match = -1;
    int free_idx = -1;
    int lru_idx = 0;
    uint64_t lru_epoch = UINT64_MAX;
    for (int i = 0; i < YW1_CMND_ACCUM_SLOTS; i++) {
        if (s_cmnd_slots[i].seq_ptr == seq) {
            match = i;
            break;
        }
        if (s_cmnd_slots[i].seq_ptr == 0 && free_idx < 0) free_idx = i;
        if (s_cmnd_slots[i].last_epoch < lru_epoch) {
            lru_epoch = s_cmnd_slots[i].last_epoch;
            lru_idx = i;
        }
    }

    if (idx == 3) {
        // State 6 outro cleanup runs once immediately before returning exit state; clear slot cleanly.
        if (match >= 0) s_cmnd_slots[match] = (Yw1CmndSeqSlot){0};
        allow_step = true;
    } else {
        int slot_idx = (match >= 0) ? match : (free_idx >= 0 ? free_idx : lru_idx);
        Yw1CmndSeqSlot *slot = &s_cmnd_slots[slot_idx];
        bool is_new = (match < 0);
        slot->seq_ptr = seq;
        slot->last_epoch = epoch;

        if (idx == 0) {
            // State 2 intro start pushes a label and advances immediately; allow frame 0 cleanly.
            slot->accum = 0.0f;
            allow_step = true;
        } else {
            if (is_new) {
                slot->accum = 1.0f;
            } else {
                slot->accum += step_30hz;
                if (slot->accum > 2.0f) slot->accum = 2.0f;
            }
            if (slot->accum >= 0.9999f) {
                slot->accum -= 1.0f;
                if (slot->accum < 0.0f) slot->accum = 0.0f;
                allow_step = true;
            } else {
                allow_step = false;
            }
        }
    }
    pthread_mutex_unlock(&s_cmnd_lock);

    if (allow_step) {
        atomic_fetch_add_explicit(&s_hits_cmnd_run, 1, memory_order_relaxed);
        static atomic_flag s_logged_cmnd = ATOMIC_FLAG_INIT;
        if (!atomic_flag_test_and_set(&s_logged_cmnd)) {
            LOG("[true60-fix] cmnd .xq 30Hz accumulator active (step=%.3fx at 0x%llx)\n",
                (double)step_30hz, (unsigned long long)site);
        }
        return 0;
    }

    // Checked at all 4 CMNDEVENT_s3 bl 0x2daa50 sites: callers discard x0/w0, zeroing x0 is safe on skip.
    c->x[0] = 0;
    atomic_fetch_add_explicit(&s_hits_cmnd_skip, 1, memory_order_relaxed);
    return 1;
}

void dispatch_log_60fps_hook_summary(void) {
    LOG("[true60-probe] hits cam60=%llu vcursor_analog=%llu vcursor_digital=%llu "
        "cam_pitch=%llu cam_yaw=%llu cmnd_run=%llu cmnd_skip=%llu\n",
        (unsigned long long)atomic_load_explicit(&s_hits_cam60, memory_order_relaxed),
        (unsigned long long)atomic_load_explicit(&s_hits_vc_analog, memory_order_relaxed),
        (unsigned long long)atomic_load_explicit(&s_hits_vc_digital, memory_order_relaxed),
        (unsigned long long)atomic_load_explicit(&s_hits_cam_pitch, memory_order_relaxed),
        (unsigned long long)atomic_load_explicit(&s_hits_cam_yaw, memory_order_relaxed),
        (unsigned long long)atomic_load_explicit(&s_hits_cmnd_run, memory_order_relaxed),
        (unsigned long long)atomic_load_explicit(&s_hits_cmnd_skip, memory_order_relaxed));
}

int rt_hook(Cpu *c, uint64_t site) {
    const GameVersion *gv = game_version();
    const GameAddrs *ga = gv ? gv->addrs : NULL;
    if (!ga || site <= MAIN_BASE) return 0;
    uint64_t off = site - MAIN_BASE;

    // ywCCamera_Rpg::Update+0x18e8 (`tbnz w19, #0`): skips initializing Eye/LookAt interpolators
    // whenever (uint32_t)dt is odd (dt == 1.0f at 60 FPS), freezing camera follow until jitter or
    // the hard-snap failsafe triggers. Site offset comes from the active GameVersion table.
    if (ga->cam60_hook_off != 0 && off == ga->cam60_hook_off && yw1_cam60_fix_active()) {
        atomic_fetch_add_explicit(&s_hits_cam60, 1, memory_order_relaxed);
        static atomic_flag s_logged_cam60 = ATOMIC_FLAG_INIT;
        if (!atomic_flag_test_and_set(&s_logged_cam60)) {
            LOG("[cam60-fix] active for %s (%.16s) at 0x%llx\n",
                (gv && gv->key) ? gv->key : "unknown",
                (gv && gv->build_id) ? gv->build_id : "unknown",
                (unsigned long long)site);
        }
        return 1;
    }

    // All true-60fps scaling/gating hooks stay completely inactive in 30 FPS mode.
    if (!c || !gl_backend_effective_60fps()) return 0;

    if (ga->vcursor_analog_hook_off != 0 && off == ga->vcursor_analog_hook_off) {
        static atomic_flag s_logged_vca = ATOMIC_FLAG_INIT;
        return yw1_scale_sreg_hook(c, ga, 3u, &s_hits_vc_analog, &s_logged_vca, "vcursor-analog", site);
    }
    if (ga->vcursor_digital_hook_off != 0 && off == ga->vcursor_digital_hook_off) {
        static atomic_flag s_logged_vcd = ATOMIC_FLAG_INIT;
        return yw1_scale_sreg_hook(c, ga, 4u, &s_hits_vc_digital, &s_logged_vcd, "vcursor-digital", site);
    }
    if (ga->cam_pitch_hook_off != 0 && off == ga->cam_pitch_hook_off) {
        static atomic_flag s_logged_pitch = ATOMIC_FLAG_INIT;
        return yw1_scale_sreg_hook(c, ga, 3u, &s_hits_cam_pitch, &s_logged_pitch, "cam-pitch", site);
    }
    if (ga->cam_yaw_hook_off != 0 && off == ga->cam_yaw_hook_off) {
        static atomic_flag s_logged_yaw = ATOMIC_FLAG_INIT;
        return yw1_scale_sreg_hook(c, ga, 2u, &s_hits_cam_yaw, &s_logged_yaw, "cam-yaw", site);
    }

    for (int i = 0; i < 4; i++) {
        if (ga->cmnd_seq_hook_offs[i] != 0 && off == ga->cmnd_seq_hook_offs[i]) {
            return yw1_cmnd_seq_gate(c, ga, i, site);
        }
    }
    return 0;
}

void rt_udf(Cpu *c, uint64_t pc) {
    (void)c;
    FATAL("undefined instruction / trap at %llx\n", pc);
}

void rt_brk(Cpu *c, uint32_t imm, uint64_t pc) {
    (void)c;
    FATAL("brk #%u at %llx\n", imm, pc);
}

// ---- crash reporting

// Debug data watchpoint: the page is protected; accesses in [lo, hi) are attributed to the host
// function (f_<guest addr>) doing them, then the page is reopened until the next re-arm.
uint64_t g_watch_lo, g_watch_hi;
uint64_t g_fault_lr;  // (the platform's handler: the faulting thread's link register, for the watch log)
static uint64_t watch_page;
static void *watch_thread(void *a) {
    (void)a;
    int r = plat_protect(watch_page, PLAT_PAGE, PLAT_PROT_NONE);
    fprintf(stderr, "[watch] page %llx protect -> %d\n", (unsigned long long)watch_page, r);
    extern volatile int g_watch_stop;
    while (!g_watch_stop) { plat_protect(watch_page, PLAT_PAGE, PLAT_PROT_NONE); usleep(100); }
    plat_protect(watch_page, PLAT_PAGE, PLAT_PROT_RW);
    fprintf(stderr, "[watch] page %llx released\n", (unsigned long long)watch_page);
    return NULL;
}
volatile int g_watch_stop;  // (set by the watcher's client: the watch ends, the page opens for good)
const char *rt_host_sym(uint64_t pc, uint64_t *off) { return host_sym(pc, off); }  // (the renderer's fault log)
void watch_arm(void) {
    if (!g_watch_lo) {  // (debug) LARECOMP_WATCH_ADDR=<lo>,<hi> (hex): who touches [lo, hi) - one page watched
        const char *e = getenv("LARECOMP_WATCH_ADDR");
        if (e) { g_watch_lo = strtoull(e, (char **)&e, 16); if (*e == ',') g_watch_hi = strtoull(e + 1, NULL, 16); }
    }
    if (!g_watch_lo || watch_page) return;
    watch_page = g_watch_lo & ~(PLAT_PAGE - 1);
    pthread_t t;
    pthread_create(&t, NULL, watch_thread, NULL);
}

// The renderer's write watch on storage buffers, called first for every fault on any thread. A plain
// pointer, not a weak symbol: an undefined weak function reference doesn't link on Mach-O.
static bool (*g_watch_hook)(uint64_t fa);
void rt_fault_watch_hook(bool (*hook)(uint64_t fa)) { g_watch_hook = hook; }
bool rt_fault_watch(uint64_t fa, uint64_t pc) {
    if (g_watch_hook && g_watch_hook(fa)) return true;
    if (!watch_page || fa < watch_page || fa >= watch_page + PLAT_PAGE) return false;
    if (fa >= g_watch_lo && fa < g_watch_hi) {
        uint64_t lr = g_fault_lr;
        static int hits;  // (LARECOMP_WATCH_ADDR) each (frame, caller) once with its offset, the first 4000
        extern uint64_t gl_backend_present_count(void);
        static uint64_t last_frame, last_pc;
        uint64_t fr = gl_backend_present_count();
        if (getenv("LARECOMP_WATCH_ADDR") && (fr != last_frame || pc != last_pc) && hits++ < 4000) {
            last_frame = fr, last_pc = pc;
            uint64_t lo = 0;
            const char *ls = host_sym(lr, &lo);
            fprintf(stderr, "[watch] frame %llu +%#llx pc %s lr %s+%llx\n", (unsigned long long)fr,
                    (unsigned long long)(fa - g_watch_lo), host_sym(pc, NULL) ? host_sym(pc, NULL) : "?", ls ? ls : "?", (unsigned long long)lo);
        }
        static char seen[64][48];
        static int nseen;
        const char *nm = host_sym(pc, NULL);
        if (!nm) nm = "?";
        char key[48];  // (each function + offset once)
        snprintf(key, sizeof key, "%.36s+%llx", nm, (unsigned long long)(fa - g_watch_lo));
        bool found = false;
        for (int i = 0; i < nseen; i++) found |= !strcmp(seen[i], key);
        if (!found && nseen < 64) {
            snprintf(seen[nseen++], 48, "%s", key);
            fprintf(stderr, "[watch] +%#llx by %s\n", fa - g_watch_lo, nm);
        }
    }
    plat_protect(watch_page, PLAT_PAGE, PLAT_PROT_RW);
    return true;
}

void rt_fault_report(const char *what, uint64_t fa, uint64_t pc, uint64_t lr) {
    rt_crash_fault(what, fa, pc);
    uint64_t po = 0, lo = 0;
    const char *ps = host_sym(pc, &po), *ls = host_sym(lr, &lo);
    fprintf(stderr, "\n*** %s accessing %#llx\n    host pc %llx (%s+%llx)\n    host lr %llx (%s)\n", what,
            (unsigned long long)fa, (unsigned long long)pc, ps ? ps : "?", (unsigned long long)po,
            (unsigned long long)lr, ls ? ls : "?");
    rt_fatal_trace();
}

void crash_handler_install(void) { plat_crash_handler_install(); }
