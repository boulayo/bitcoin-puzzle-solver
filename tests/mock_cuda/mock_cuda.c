/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* mock_cuda.c - a fake CUDA driver (libcuda.so.1 / nvcuda.dll) for testing the CUDA code path without a GPU.
 *
 * It implements the driver-API entry points pzsolve uses. Modules are recognised by comparing the PTX image with
 * the embedded copies of the .ptx files of src/kernels/ptx; launches run the very same kernel sources compiled as C (kern.c), one
 * work-item after the other. Every call is checked: unknown pointers, copies outside an allocation, launch shapes the
 * kernels were not compiled for, wrong argument lists, a buffer smaller than what the kernel reads or writes of it - any
 * misuse by the host code fails the call and is printed.
 * What it cannot check is the PTX itself (that is the NVIDIA driver's JIT) - the GPU self-test covers it at start-up.
 *
 * Environment, read once in the first cuInit (mock_env): PZ_MOCK_DEVICES=n shows n devices (PZ_MOCK_SAME_NAME=1: all with
 * one name), PZ_MOCK_COUNT=1 reports the modules loaded and the kernels launched at exit, PZ_MOCK_FAIL_FILE=path fails one
 * launch while that file exists, PZ_MOCK_SMS=n and PZ_MOCK_MEM=GiB make the devices report n SMs (default 2) and that much
 * memory (default 1), like a large card. The two-state variables are on with any value except empty and 0, as in pzsolve.
 * This library is not linked with pzsolve, so it has its own small reader. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/kernels/pz_kang.h"   /* the sizes of the buffers of the kangaroo kernel */

#ifdef _WIN32
#include <windows.h>
#define EXPORT __declspec(dllexport)
#define PZ_MOCK_TLS
#else
#include <sched.h>
#define EXPORT __attribute__((visibility("default")))
#define PZ_MOCK_TLS _Thread_local   /* see pz_host.h */
#endif

typedef unsigned int uint;
typedef unsigned long long CUdeviceptr;
typedef int CUresult;

PZ_MOCK_TLS unsigned pz_mock_gid;

/* The driver is used by several threads at once when PZ_MOCK_DEVICES asks for more than one device (the start-up of the GPUs runs one thread
 * for each). The tables below are guarded by a small lock; on Windows, where the work-item index of the kernels is not thread-local, a second
 * lock lets one launch run at a time. */
static int g_lock;
#ifdef _WIN32
static int g_emul_lock;
#endif
static void spin_wait(void)
{
#ifdef _WIN32
    Sleep(0);
#else
    sched_yield();
#endif
}
static void lock(int *l) { while (__atomic_exchange_n(l, 1, __ATOMIC_ACQUIRE)) spin_wait(); }
static void unlock(int *l) { __atomic_store_n(l, 0, __ATOMIC_RELEASE); }

typedef void (*search_fn)(const uint *prm, const uint *gtab, uint *hits, const uint max_hits, const uint pz_n);
typedef void (*kang_fn)(uint *state, const uint *jump, uint *dps, uint *dpcount, uint *rlist, uint *rcount, unsigned short *hist, const uint rounds,
                        const uint dp_mask_lo, const uint dp_mask_hi, const uint cap_lo, const uint cap_hi, const uint dps_cap, const uint rlist_cap,
                        const uint R, const uint step_lo, const uint step_hi, const uint pz_n);
#define DECL_SEARCH(h) void mock_search##h(const uint *prm, const uint *gtab, uint *hits, const uint max_hits, const uint pz_n);
#define DECL_KANG(name) void mock_##name(uint *state, const uint *jump, uint *dps, uint *dpcount, uint *rlist, uint *rcount, unsigned short *hist, \
                                       const uint rounds, const uint dp_mask_lo, const uint dp_mask_hi, const uint cap_lo, const uint cap_hi, \
                                       const uint dps_cap, const uint rlist_cap, const uint R, const uint step_lo, const uint step_hi, const uint pz_n);
void pz_test_fe(const uint *in, uint *out, const uint pz_n);
void pz_test_hash(const uint *in, uint *out, const uint pz_n);
void pz_test_ec(const uint *in, uint *out, const uint pz_n);
void pz_diag_bw(const uint *src, uint *dst, const uint wpi, const uint pz_n);
void pz_diag_alu(uint *out, const uint mode, const uint iters, const uint pz_n);

enum { E_OK = 0, E_INVALID_VALUE = 1, E_OUT_OF_MEMORY = 2, E_INVALID_IMAGE = 200, E_INVALID_CONTEXT = 201, E_NOT_FOUND = 500, E_LAUNCH = 701 };

#define MAX_DEVICES 8
static int g_init;
static int g_ndev = 1;                  /* PZ_MOCK_DEVICES=n (1 to 8): how many devices the driver shows */
static int g_same_name;                 /* PZ_MOCK_SAME_NAME=1: they all have the same name, like the cards of one model in a machine */
static int g_count;                     /* PZ_MOCK_COUNT=1: report the counts at exit */
static char g_fail_file[1024];          /* PZ_MOCK_FAIL_FILE=path (empty: none) */
static int g_sms = 2;                   /* PZ_MOCK_SMS=n: SMs of each device (small by default: the mock runs on the CPU) */
static int g_mem_gib = 1;               /* PZ_MOCK_MEM=n: GiB of memory of each device */
static int g_ctx_tokens[MAX_DEVICES];   /* a context is the address of the token of its device */
static void *g_current;                 /* the context last made current (checked only for "there is one") */
#define CURRENT() __atomic_load_n(&g_current, __ATOMIC_RELAXED)
#define SET_CURRENT(c) __atomic_store_n(&g_current, (c), __ATOMIC_RELAXED)

static int fail(int code, const char *what)
{
    fprintf(stderr, "[mock CUDA] misuse: %s\n", what);
    return code;
}

/* ---- allocations (checked) ---- */
typedef struct { char *p; size_t n; } alloc_t;
static alloc_t g_allocs[4096];

static alloc_t *find_alloc(CUdeviceptr d, size_t n)
{
    char *p = (char *)(uintptr_t)d;
    alloc_t *found = NULL;
    lock(&g_lock);
    for (int i = 0; i < 4096 && !found; i++)
        if (g_allocs[i].p && p >= g_allocs[i].p && p + n <= g_allocs[i].p + g_allocs[i].n) found = &g_allocs[i];
    unlock(&g_lock);
    return found;
}

/* ---- modules and functions ---- */
/* the modules the driver knows (by their exact PTX text) and the C build of each kernel */
enum { M_LINEAR, M_KANG, M_TEST };
#include "mock_mods.h"   /* generated from src/kernels/ptx/modules.txt (Makefile): the modules, the kernel run for each, and MODS */
#define M_COUNT ((int)(sizeof MODS / sizeof *MODS))
typedef struct { int kind; } module_t;          /* kind = index in MODS + 1 (0 = free slot) */
typedef struct { int kind; int which; } func_t;   /* kind = index in MODS */
static module_t g_mods[64];
static func_t g_funcs[4096];
static int g_nfuncs;

/* PZ_MOCK_COUNT=1: at exit, how many modules were loaded (each one is a JIT compilation on a real driver) and kernels launched. */
static unsigned long g_loads, g_unloads, g_launches;
#define COUNT(c) __atomic_fetch_add(&(c), 1, __ATOMIC_RELAXED)
static void report_counts(void)
{
    fprintf(stderr, "[mock CUDA] cuModuleLoadDataEx: %lu, cuModuleUnload: %lu, cuLaunchKernel: %lu\n", g_loads, g_unloads, g_launches);
}

static int mock_flag(const char *name)
{
    const char *v = getenv(name);
    return v && v[0] && strcmp(v, "0") != 0;
}

/* The only place of this file that reads the environment. */
static void mock_env(void)
{
    g_count = mock_flag("PZ_MOCK_COUNT");
    const char *nd = getenv("PZ_MOCK_DEVICES");
    if (nd && nd[0]) {
        char *end;
        const long n = strtol(nd, &end, 10);
        if (*end) fprintf(stderr, "[mock CUDA] PZ_MOCK_DEVICES=%s ignored (expected a number from 1 to %d)\n", nd, MAX_DEVICES);
        else {
            g_ndev = n < 1 ? 1 : n > MAX_DEVICES ? MAX_DEVICES : (int)n;
            g_same_name = mock_flag("PZ_MOCK_SAME_NAME");
        }
    }
    const char *sm = getenv("PZ_MOCK_SMS"), *mem = getenv("PZ_MOCK_MEM");
    if (sm && atoi(sm) > 0) g_sms = atoi(sm);
    if (mem && atoi(mem) > 0) g_mem_gib = atoi(mem);
    const char *ff = getenv("PZ_MOCK_FAIL_FILE");
    if (ff && strlen(ff) < sizeof g_fail_file) strcpy(g_fail_file, ff);
}

EXPORT CUresult cuInit(unsigned flags)
{
    if (flags) return fail(E_INVALID_VALUE, "cuInit flags");
    lock(&g_lock);                                 /* the GPUs start in one thread each: the environment is read once */
    if (!g_init) {
        mock_env();
        if (g_count) atexit(report_counts);
        g_init = 1;
    }
    unlock(&g_lock);
    return E_OK;
}
EXPORT CUresult cuDriverGetVersion(int *v) { *v = 12080; return E_OK; }
EXPORT CUresult cuDeviceGetCount(int *n) { if (!g_init) return 3; *n = g_ndev; return E_OK; }
EXPORT CUresult cuDeviceGet(int *d, int ord) { if (ord < 0 || ord >= g_ndev) return fail(E_INVALID_VALUE, "device ordinal"); *d = ord; return E_OK; }
EXPORT CUresult cuDeviceGetName(char *name, int len, int d)
{
    if (g_ndev == 1 || g_same_name) snprintf(name, (size_t)len, "Mock CUDA GPU (CPU)");
    else snprintf(name, (size_t)len, "Mock CUDA GPU %d (CPU)", d);
    return E_OK;
}
EXPORT CUresult cuDeviceTotalMem_v2(size_t *b, int d) { (void)d; *b = (size_t)g_mem_gib << 30; return E_OK; }

EXPORT CUresult cuDeviceGetAttribute(int *v, int attr, int d)
{
    switch (attr) {
    case 13: *v = 1500000; return E_OK;   /* clock, kHz */
    case 16: *v = g_sms; return E_OK;     /* SMs */
    case 18: *v = 0; return E_OK;         /* integrated */
    case 36: *v = 6001000; return E_OK;   /* memory clock, kHz */
    case 38: *v = 10 << 20; return E_OK;  /* L2 cache (large enough to exercise the cache-sized herd variants) */
    case 81: *v = 102400; return E_OK;    /* shared memory per SM */
    case 37: *v = 128; return E_OK;       /* memory bus width, bits */
    case 33: *v = 99 + d; return E_OK;    /* PCI bus */
    case 34: *v = 0; return E_OK;
    case 75: *v = 8; return E_OK;         /* compute capability 8.6 */
    case 76: *v = 6; return E_OK;
    default: return fail(E_INVALID_VALUE, "unknown device attribute");
    }
}

static int valid_ctx(const void *ctx) { return ctx >= (const void *)g_ctx_tokens && ctx < (const void *)(g_ctx_tokens + g_ndev); }

EXPORT CUresult cuCtxCreate_v2(void **ctx, unsigned flags, int d)
{
    if (flags & ~7u) return fail(E_INVALID_VALUE, "context flags");
    if (d < 0 || d >= g_ndev) return fail(E_INVALID_VALUE, "context for an unknown device");
    *ctx = &g_ctx_tokens[d];
    SET_CURRENT(*ctx);
    return E_OK;
}
EXPORT CUresult cuCtxDestroy_v2(void *ctx) { if (!valid_ctx(ctx)) return fail(E_INVALID_CONTEXT, "cuCtxDestroy"); return E_OK; }
EXPORT CUresult cuCtxSetCurrent(void *ctx) { if (!valid_ctx(ctx)) return fail(E_INVALID_CONTEXT, "cuCtxSetCurrent"); SET_CURRENT(ctx); return E_OK; }
EXPORT CUresult cuCtxSynchronize(void) { return CURRENT() ? E_OK : fail(E_INVALID_CONTEXT, "no current context"); }

EXPORT CUresult cuModuleLoadDataEx(void **mod, const void *image, unsigned nopt, int *opts, void **vals)
{
    (void)opts; (void)vals;
    COUNT(g_loads);
    if (!CURRENT()) return fail(E_INVALID_CONTEXT, "module load without a context");
    if (nopt > 8) return fail(E_INVALID_VALUE, "JIT options");
    for (int k = 0; k < M_COUNT; k++) {
        if (strcmp((const char *)image, (const char *)MODS[k].ptx) != 0) continue;
        CUresult rc = E_OUT_OF_MEMORY;
        lock(&g_lock);
        for (int i = 0; i < 64; i++)
            if (!g_mods[i].kind) { g_mods[i].kind = k + 1; *mod = &g_mods[i]; rc = E_OK; break; }
        unlock(&g_lock);
        return rc == E_OK ? rc : fail(rc, "too many modules");
    }
    return fail(E_INVALID_IMAGE, "unknown PTX image");
}

EXPORT CUresult cuModuleUnload(void *mod)
{
    module_t *m = mod;
    if (!m || m < g_mods || m >= g_mods + 64 || !m->kind) return fail(E_INVALID_VALUE, "cuModuleUnload");
    COUNT(g_unloads);
    lock(&g_lock);
    m->kind = 0;
    unlock(&g_lock);
    return E_OK;
}

EXPORT CUresult cuModuleGetFunction(void **f, void *mod, const char *name)
{
    module_t *m = mod;
    if (!m || !m->kind) return fail(E_INVALID_VALUE, "invalid module");
    int kind = m->kind - 1, which = -1;
    if (MODS[kind].kind == M_LINEAR && !strcmp(name, "pz_search")) which = 0;
    if (MODS[kind].kind == M_KANG && !strcmp(name, "pz_kang_step")) which = 0;
    if (MODS[kind].kind == M_TEST)
        which = !strcmp(name, "pz_test_fe") ? 0 : !strcmp(name, "pz_test_hash") ? 1 : !strcmp(name, "pz_test_ec") ? 2
              : !strcmp(name, "pz_diag_bw") ? 3 : !strcmp(name, "pz_diag_alu") ? 4 : -1;
    if (which < 0) return E_NOT_FOUND;
    lock(&g_lock);
    if (g_nfuncs >= 4096) { unlock(&g_lock); return fail(E_OUT_OF_MEMORY, "too many functions"); }
    g_funcs[g_nfuncs] = (func_t){kind, which};
    *f = &g_funcs[g_nfuncs++];
    unlock(&g_lock);
    return E_OK;
}

EXPORT CUresult cuFuncGetAttribute(int *v, int attr, void *f)
{
    (void)f;
    if (attr != 0) return fail(E_INVALID_VALUE, "function attribute");
    *v = 128;   /* __launch_bounds__(128) */
    return E_OK;
}

EXPORT CUresult cuMemAlloc_v2(CUdeviceptr *d, size_t n)
{
    if (!CURRENT()) return fail(E_INVALID_CONTEXT, "allocation without a context");
    if (n == 0) return fail(E_INVALID_VALUE, "allocation of 0 bytes");
    char *p = malloc(n);
    if (!p) return E_OUT_OF_MEMORY;
    memset(p, 0xA5, n);   /* like real device memory: garbage until written */
    CUresult rc = E_OUT_OF_MEMORY;
    lock(&g_lock);
    for (int i = 0; i < 4096; i++) {
        if (g_allocs[i].p) continue;
        g_allocs[i] = (alloc_t){p, n};
        *d = (CUdeviceptr)(uintptr_t)p;
        rc = E_OK;
        break;
    }
    unlock(&g_lock);
    if (rc != E_OK) free(p);
    return rc;
}

EXPORT CUresult cuMemFree_v2(CUdeviceptr d)
{
    char *p = NULL;
    lock(&g_lock);
    for (int i = 0; i < 4096; i++)
        if (g_allocs[i].p == (char *)(uintptr_t)d) { p = g_allocs[i].p; g_allocs[i].p = NULL; break; }
    unlock(&g_lock);
    if (!p) return fail(E_INVALID_VALUE, "cuMemFree of an unknown pointer");
    free(p);
    return E_OK;
}

EXPORT CUresult cuMemcpyHtoD_v2(CUdeviceptr d, const void *src, size_t n)
{
    if (!find_alloc(d, n)) return fail(E_INVALID_VALUE, "copy to the GPU outside an allocation");
    memcpy((void *)(uintptr_t)d, src, n);
    return E_OK;
}

EXPORT CUresult cuMemcpyDtoH_v2(void *dst, CUdeviceptr d, size_t n)
{
    if (!find_alloc(d, n)) return fail(E_INVALID_VALUE, "copy from the GPU outside an allocation");
    memcpy(dst, (const void *)(uintptr_t)d, n);
    return E_OK;
}

EXPORT CUresult cuMemsetD8_v2(CUdeviceptr d, unsigned char v, size_t n)
{
    if (!find_alloc(d, n)) return fail(E_INVALID_VALUE, "memset outside an allocation");
    memset((void *)(uintptr_t)d, v, n);
    return E_OK;
}

/* Argument i of a launch, a buffer of which the kernel reads or writes `words` 32-bit words: NULL, and *bad set, unless they
 * lie inside one allocation. */
static void *buf_arg(void **params, int i, size_t words, int *bad)
{
    CUdeviceptr d = *(CUdeviceptr *)params[i];
    if (!find_alloc(d, words * 4)) { *bad = 1; return NULL; }
    return (void *)(uintptr_t)d;
}

static CUresult launch_kernel(void *fv, unsigned gx, unsigned gy, unsigned gz, unsigned bx, unsigned by, unsigned bz, unsigned shmem, void *stream,
                              void **params, void **extra)
{
    func_t *f = fv;
    COUNT(g_launches);
    /* PZ_MOCK_FAIL_FILE=path: while that file exists, the next launch fails once and removes it, like a device reset after
     * the machine slept (the test creates the file while a campaign runs) */
    lock(&g_lock);
    FILE *fp = g_fail_file[0] ? fopen(g_fail_file, "r") : NULL;
    if (fp) {
        fclose(fp);
        remove(g_fail_file);
    }
    unlock(&g_lock);
    if (fp) return fail(E_LAUNCH, "injected failure (PZ_MOCK_FAIL_FILE)");
    if (!CURRENT()) return fail(E_INVALID_CONTEXT, "launch without a context");
    if (!f || f < g_funcs || f >= g_funcs + __atomic_load_n(&g_nfuncs, __ATOMIC_RELAXED)) return fail(E_INVALID_VALUE, "unknown function");
    if (gy != 1 || gz != 1 || by != 1 || bz != 1 || shmem || stream || extra || !params) return fail(E_INVALID_VALUE, "launch shape");
    if (bx == 0 || bx > 128 || gx == 0) return fail(E_INVALID_VALUE, "block above __launch_bounds__(128) or empty grid");
    const unsigned long long total = (unsigned long long)gx * bx;
    const int kind = MODS[f->kind].kind, nargs = kind == M_LINEAR ? 5 : kind == M_KANG ? 18 : f->which >= 3 ? 4 : 3;
    const size_t size = (size_t)MODS[f->kind].size;                 /* HALF of a linear kernel, NK of a kangaroo kernel */
    const uint n = *(uint *)params[nargs - 1];                      /* the work-items: the last argument of every kernel */
    if (n > total || total - n >= bx) return fail(E_INVALID_VALUE, "grid inconsistent with the number of work-items");
    /* The buffers are checked against what the kernel reads and writes of them, which is the layout that the host and the kernel
     * have to agree on (the comments at the top of the pz_*.cl files): a host buffer that is too small fails the launch here. */
    int bad = 0;
    if (kind == M_LINEAR) {             /* pz_search(prm, gtab, hits, max_hits, n) */
        const uint maxh = *(uint *)params[3];
        const uint *prm = buf_arg(params, 0, 54, &bad), *gtab = buf_arg(params, 1, size * 16, &bad);
        uint *hits = buf_arg(params, 2, 2 + 2 * (size_t)maxh, &bad);
        if (bad) return fail(E_INVALID_VALUE, "pz_search: a buffer that is no allocation, or smaller than the kernel uses");
        for (unsigned long long g = 0; g < total; g++) { pz_mock_gid = (unsigned)g; MODS[f->kind].search(prm, gtab, hits, maxh, n); }
        return E_OK;
    }
    if (kind == M_KANG) {               /* pz_kang_step(state, jump, dps, dpcount, rlist, rcount, hist, 10 numbers, n) */
        uint u[10];
        for (int i = 0; i < 10; i++) u[i] = *(uint *)params[7 + i];
        const uint rounds = u[0], dps_cap = u[5], rlist_cap = u[6], R = u[7];
        const size_t K = size * n;      /* walkers */
        uint *state = buf_arg(params, 0, K * KANG_STATE_WORDS, &bad), *jump = buf_arg(params, 1, ((size_t)R + KANG_NESC) * KANG_JUMP_WORDS, &bad);
        uint *dps = buf_arg(params, 2, (size_t)dps_cap * KANG_DP_WORDS, &bad), *dpcount = buf_arg(params, 3, 1, &bad);
        uint *rlist = buf_arg(params, 4, rlist_cap, &bad), *rcount = buf_arg(params, 5, 1, &bad);
        unsigned short *hist = buf_arg(params, 6, (K * rounds + 1) / 2, &bad);      /* 16 bits per walker and round */
        if (bad) return fail(E_INVALID_VALUE, "pz_kang_step: a buffer that is no allocation, or smaller than the kernel uses");
        for (unsigned long long g = 0; g < total; g++) {
            pz_mock_gid = (unsigned)g;
            MODS[f->kind].kang(state, jump, dps, dpcount, rlist, rcount, hist, rounds, u[1], u[2], u[3], u[4], dps_cap, rlist_cap, R, u[8], u[9], n);
        }
        return E_OK;
    }
    if (f->which == 3) {                /* pz_diag_bw(src, dst, wpi, n) */
        const uint wpi = *(uint *)params[2];
        const uint *src = buf_arg(params, 0, (size_t)wpi * n, &bad);
        uint *dst = buf_arg(params, 1, (size_t)wpi * n, &bad);
        if (bad) return fail(E_INVALID_VALUE, "pz_diag_bw: a buffer that is no allocation, or smaller than the kernel uses");
        for (unsigned long long g = 0; g < total; g++) { pz_mock_gid = (unsigned)g; pz_diag_bw(src, dst, wpi, n); }
        return E_OK;
    }
    if (f->which == 4) {                /* pz_diag_alu(out, mode, iters, n) */
        const uint mode = *(uint *)params[1], iters = *(uint *)params[2];
        uint *o = buf_arg(params, 0, n, &bad);
        if (bad) return fail(E_INVALID_VALUE, "pz_diag_alu: a buffer that is no allocation, or smaller than the kernel uses");
        for (unsigned long long g = 0; g < total; g++) { pz_mock_gid = (unsigned)g; pz_diag_alu(o, mode, iters, n); }
        return E_OK;
    }
    /* pz_test_fe, pz_test_hash, pz_test_ec (in, out, n): the words of an item in each buffer */
    static const struct { void (*k)(const uint *, uint *, const uint); size_t in, out; } TESTS[] = {{pz_test_fe, 16, 64}, {pz_test_hash, 9, 5}, {pz_test_ec, 33, 17}};
    const uint *in = buf_arg(params, 0, TESTS[f->which].in * n, &bad);
    uint *out = buf_arg(params, 1, TESTS[f->which].out * n, &bad);
    if (bad) return fail(E_INVALID_VALUE, "a test kernel: a buffer that is no allocation, or smaller than the kernel uses");
    for (unsigned long long g = 0; g < total; g++) { pz_mock_gid = (unsigned)g; TESTS[f->which].k(in, out, n); }
    return E_OK;
}

EXPORT CUresult cuLaunchKernel(void *fv, unsigned gx, unsigned gy, unsigned gz, unsigned bx, unsigned by, unsigned bz, unsigned shmem, void *stream,
                               void **params, void **extra)
{
#ifdef _WIN32
    lock(&g_emul_lock);                 /* the kernels' work-item index is a plain global there */
#endif
    const CUresult rc = launch_kernel(fv, gx, gy, gz, bx, by, bz, shmem, stream, params, extra);
#ifdef _WIN32
    unlock(&g_emul_lock);
#endif
    return rc;
}

EXPORT CUresult cuGetErrorString(CUresult rc, const char **s)
{
    *s = rc == 0 ? "no error" : "mock CUDA error";
    return E_OK;
}
