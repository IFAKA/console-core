/*
 * prof_plugin.c - a QEMU plugin that counts the instructions of the drawing, exactly (./prof.sh, PICO.md).
 *
 * "Drawing" is what hal_picoplay.c's frame does between the entry of game_plan() and the entry of game_audio():
 * game_plan, game_draw per strip, the strip writes, game_drawn. Update and sound are not counted. QEMU runs the
 * code in blocks (translation blocks, TBs); the plugin counts how often each block runs and how long it is.
 *
 * Arguments (comma list, addresses in hex without 0x):
 *   start=ADDR   the address of game_plan      end=ADDR   the address of game_audio
 *   skip=N       frames 0..N-1 are not added to the per-block counts (the walk to the spot)
 *   spike=N      only frames with N instructions or more are added to the counts (the split of the spikes alone)
 *   prefix=PATH  writes PATH.frames: one line per frame, the draw instructions of that frame
 *                writes PATH.pc: one line per block with a count: "COUNT ADDR ADDR ..." (every instruction's address)
 *                (the counts are the sums over the frames from SKIP on; prof_split.py turns them into the function split)
 *
 * Heat camera (./prof.sh --flame, PICO.md "The heat camera"), only with flame=1; without it nothing below runs:
 *   flame=1      a cycle model and a shadow call stack: every instruction costs 1 cycle, a TB costs taken=N more (a branch),
 *                an instruction fetched from flash (0x10000000..0x10ffffff) goes through a 16 KB 2-way XIP cache with 8-byte
 *                lines (LRU) and a miss costs miss=N cycles. The cache sees every instruction, also outside the drawing.
 *   kb=N         cache size in KB (default 16; to test the model's sensitivity)
 *   seq=N        (default off) a miss on the line after the last filled one costs N, any other miss costs miss=
 *   repl=random  random way on a miss (RP2350; default lru)
 *   miss=N       miss penalty in cycles      taken=N   extra cycles per translation block (a branch)
 *   writes PATH.cyc    one line per frame: "cycles insns stall"
 *          PATH.flame  "NODE TBADDR cycles insns stall" per (call-stack node, block) of the measured frames, and PATH.nodes
 *          "NODE PARENT TARGET" (prof_split-style symbols are looked up by hal/qemu/flame_fold.py)
 *   Calls and returns are found from the last instruction of a block (BL, BLX Rm; BX LR, POP {..PC}, LDM SP!,{..PC},
 *   LDR PC,[SP],#4). A return that lands where no frame expects it is a resync: the stack is cut to the nearest frame
 *   that does, or one frame, and that block's cycles go to the node "unattributed" (node 1).
 *   Loads from flash (tables, literal pools) go through the same cache and stall the block that loads. Not modelled:
 *   data-cache of SRAM banks, DMA, the second core, branch prediction, the real flash timing.
 *
 * Build (./prof.sh does it): cc -shared -fPIC -undefined dynamic_lookup -I<qemu-plugin.h dir> $(pkg-config --cflags glib-2.0)
 */
#include <qemu-plugin.h>
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

typedef struct { uint64_t count, fcount; int n, touched; uint64_t *a; uint8_t *sz; uint32_t id, end; int kind; } tb_t;

static GPtrArray *tbs;
static uint64_t start_a, end_a, ftotal;
static int in_draw, skip, frame_no;
static uint64_t spike;                 /* spike=N: only frames of N instructions or more go into the .pc counts */
static GPtrArray *touched;
static char prefix[256] = "prof";
static FILE *frames_f;

/* ---- flame mode ---- */
#define FLASH_LO 0x10000000u
#define FLASH_HI 0x10ffffffu
#define SETS 1024                       /* 16 KB / 8-byte lines / 2 ways (kb=N changes the size, a power of 2, up to 16) */
#define STK 512
enum { K_NONE, K_CALL, K_RET };
typedef struct { uint32_t parent, target; } node_t;
typedef struct { uint64_t cyc, insns, stall; } acc_t;
static int flame, miss_pen = 20, taken_pen, seq_pen = -1, repl_rand;
static uint32_t last_fill = 0xfffffff0u, rng = 12345u;   /* last line filled from flash; xorshift state for random replacement */
static uint32_t ctag[SETS][2], clru[SETS], nsets = SETS;     /* tag+1 (0 = empty); clru = the way used last */
static uint32_t prev_line = 0xffffffffu;
static GArray *nodes;                           /* node 0 = the draw (root), 1 = unattributed */
static GHashTable *node_idx, *accs;
static uint32_t stk_node[STK], stk_ret[STK];
static int sp, started, pending;
static uint32_t pend_addr;
static uint64_t f_cyc, f_ins, f_stall, tot_cyc, tot_ins, tot_stall, unacc_cyc, resyncs;
static FILE *cyc_f;
static acc_t *cur_acc;                 /* the block now running (its acc), for the loads it makes */
static uint64_t data_miss, data_load;

static void on_start(unsigned vi, void *ud)
{
    (void)vi; (void)ud;
    in_draw = 1; ftotal = 0;
    sp = 0; pending = K_NONE; started = 1; f_cyc = f_ins = f_stall = 0;
}

static void on_end(unsigned vi, void *ud)
{
    (void)vi; (void)ud;
    if (!in_draw) return;
    in_draw = 0;
    if (flame) {
        fprintf(cyc_f, "%llu %llu %llu\n", (unsigned long long)f_cyc, (unsigned long long)f_ins, (unsigned long long)f_stall);
        if (frame_no >= skip) { tot_cyc += f_cyc; tot_ins += f_ins; tot_stall += f_stall; }
    }
    int keep = frame_no >= skip && ftotal >= spike;
    for (guint i = 0; i < touched->len; i++) {
        tb_t *t = g_ptr_array_index(touched, i);
        if (keep) t->count += t->fcount;
        t->fcount = 0; t->touched = 0;
    }
    g_ptr_array_set_size(touched, 0);
    frame_no++;
    fprintf(frames_f, "%llu\n", (unsigned long long)ftotal);
}

static void on_block(unsigned vi, void *ud)
{
    (void)vi;
    tb_t *t = ud;
    if (!in_draw) return;
    if (!t->touched) { t->touched = 1; g_ptr_array_add(touched, t); }
    t->fcount++;
    ftotal += (uint64_t)t->n;
}

static uint32_t child(uint32_t parent, uint32_t target)
{
    uint64_t key = ((uint64_t)parent << 32) | target;
    gpointer v = g_hash_table_lookup(node_idx, GSIZE_TO_POINTER(key));
    if (v) return (uint32_t)GPOINTER_TO_SIZE(v) - 1;
    node_t n = { parent, target };
    g_array_append_val(nodes, n);
    uint32_t id = nodes->len - 1;
    g_hash_table_insert(node_idx, GSIZE_TO_POINTER(key), GSIZE_TO_POINTER((gsize)id + 1));
    return id;
}

/* one cache line looked up: 0 on a hit, else the miss penalty in cycles. seq=N (>= 0): a miss on the line right after the
   last one filled continues the open flash transfer and costs seq; any other miss costs miss (RP2350 QMI, PICO.md) */
static int xip_line(uint32_t line)
{
    uint32_t set = line & (nsets - 1), tag = (line / nsets) + 1;
    if (ctag[set][0] == tag) { clru[set] = 0; return 0; }
    if (ctag[set][1] == tag) { clru[set] = 1; return 0; }
    uint32_t w;
    if (repl_rand) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; w = (rng >> 8) & 1; }
    else w = clru[set] ^ 1;              /* the way not used last */
    ctag[set][w] = tag; clru[set] = w;
    int pen = (seq_pen >= 0 && line == last_fill + 1) ? seq_pen : miss_pen;
    last_fill = line;
    return pen;
}

/* a load from flash (a constant table, a literal pool) goes through the same cache; its miss stalls the running block */
static void on_mem(unsigned vi, qemu_plugin_meminfo_t info, uint64_t va, void *ud)
{
    (void)vi; (void)ud;
    if (va < FLASH_LO || va > FLASH_HI) return;
    uint32_t l0 = (uint32_t)va >> 3, l1 = ((uint32_t)va + (1u << qemu_plugin_mem_size_shift(info)) - 1) >> 3;
    uint64_t st = 0;
    data_load++;
    for (uint32_t l = l0; l <= l1; l++)
        if (l != prev_line) { prev_line = l; st += (uint64_t)xip_line(l); }
    if (!st) return;
    data_miss++;
    if (in_draw) {
        f_cyc += st; f_stall += st;
        if (cur_acc) { cur_acc->cyc += st; cur_acc->stall += st; }
    }
}

static void on_tb(unsigned vi, void *ud)
{
    (void)vi;
    tb_t *t = ud;
    uint64_t stall = 0;
    for (int i = 0; i < t->n; i++) {
        uint32_t a = (uint32_t)t->a[i];
        if (a < FLASH_LO || a > FLASH_HI) continue;
        uint32_t l0 = a >> 3, l1 = (a + t->sz[i] - 1) >> 3;
        for (uint32_t l = l0; l <= l1; l++)
            if (l != prev_line) { prev_line = l; stall += (uint64_t)xip_line(l); }
    }
    cur_acc = NULL;
    if (!in_draw) { pending = K_NONE; return; }
    uint64_t cyc = (uint64_t)t->n + stall + (uint64_t)taken_pen;
    int unattr = 0;
    uint32_t a0 = (uint32_t)t->a[0];
    uint32_t cur = sp ? stk_node[sp - 1] : 0;
    if (started) {                       /* game_plan's first block: the first frame of the stack */
        started = 0;
        if (sp < STK) { stk_node[sp] = child(cur, a0); stk_ret[sp++] = 0; }
    } else if (pending == K_CALL) {
        if (a0 != pend_addr && sp < STK) { stk_node[sp] = child(cur, a0); stk_ret[sp++] = pend_addr; }
    } else if (pending == K_RET && a0 != pend_addr && sp > 0) {
        int j = sp - 1;
        while (j >= 0 && stk_ret[j] != a0) j--;
        if (j >= 0) sp = j;
        else if (sp == 1) sp = 0;        /* back into the frame function that called game_plan */
        else { sp--; unattr = 1; resyncs++; }
    }
    uint32_t node = unattr ? 1 : (sp ? stk_node[sp - 1] : 0);
    pending = t->kind;
    pend_addr = t->end;
    f_cyc += cyc; f_ins += (uint64_t)t->n; f_stall += stall;
    if (frame_no < skip) return;
    if (unattr) unacc_cyc += cyc;
    uint64_t key = ((uint64_t)node << 32) | t->id;
    acc_t *c = g_hash_table_lookup(accs, GSIZE_TO_POINTER(key));
    if (!c) { c = g_new0(acc_t, 1); g_hash_table_insert(accs, GSIZE_TO_POINTER(key), c); }
    c->cyc += cyc; c->insns += (uint64_t)t->n; c->stall += stall;
    cur_acc = c;
}

/* what the last instruction of a block does to the call stack (Thumb-2) */
static int classify(const uint8_t *b, size_t sz)
{
    unsigned h1 = b[0] | (b[1] << 8), h2 = sz == 4 ? (unsigned)(b[2] | (b[3] << 8)) : 0;
    if (sz == 2) {
        if ((h1 & 0xff87) == 0x4780) return K_CALL;               /* BLX Rm */
        if (h1 == 0x4770) return K_RET;                           /* BX LR */
        if ((h1 & 0xfe00) == 0xbc00 && (h1 & 0x100)) return K_RET; /* POP {..,PC} */
        return K_NONE;
    }
    if ((h1 & 0xf800) == 0xf000 && (h2 & 0xd000) == 0xd000) return K_CALL;   /* BL */
    if (h1 == 0xe8bd && (h2 & 0x8000)) return K_RET;                         /* POP.W {..,PC} */
    if (h1 == 0xf85d && h2 == 0xfb04) return K_RET;                          /* LDR PC,[SP],#4 */
    return K_NONE;
}

static void on_translate(struct qemu_plugin_tb *tb, void *ud)
{
    (void)ud;
    tb_t *t = g_new0(tb_t, 1);
    t->n = (int)qemu_plugin_tb_n_insns(tb);
    t->a = g_new(uint64_t, (guint)t->n);
    g_ptr_array_add(tbs, t);
    t->sz = g_new(uint8_t, (guint)t->n);
    t->id = tbs->len - 1;
    for (int i = 0; i < t->n; i++) {
        struct qemu_plugin_insn *in = qemu_plugin_tb_get_insn(tb, (size_t)i);
        t->a[i] = qemu_plugin_insn_vaddr(in);
        t->sz[i] = (uint8_t)qemu_plugin_insn_size(in);
        if (flame) qemu_plugin_register_vcpu_mem_cb(in, on_mem, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_R, NULL);
        if (flame && i == t->n - 1) {
            uint8_t b[4] = {0};
            qemu_plugin_insn_data(in, b, sizeof b);
            t->kind = classify(b, t->sz[i]);
            t->end = (uint32_t)t->a[i] + t->sz[i];
        }
    }
    if (t->a[0] == start_a) qemu_plugin_register_vcpu_tb_exec_cb(tb, on_start, QEMU_PLUGIN_CB_NO_REGS, NULL);
    if (t->a[0] == end_a) qemu_plugin_register_vcpu_tb_exec_cb(tb, on_end, QEMU_PLUGIN_CB_NO_REGS, NULL);
    qemu_plugin_register_vcpu_tb_exec_cb(tb, on_block, QEMU_PLUGIN_CB_NO_REGS, t);
    if (flame) qemu_plugin_register_vcpu_tb_exec_cb(tb, on_tb, QEMU_PLUGIN_CB_NO_REGS, t);
}

static gint cmp_key(gconstpointer a, gconstpointer b)
{
    uint64_t x = GPOINTER_TO_SIZE(a), y = GPOINTER_TO_SIZE(b);
    return x < y ? -1 : x > y;
}

static void write_flame(void)
{
    char fn[300];
    snprintf(fn, sizeof fn, "%s.nodes", prefix);
    FILE *f = fopen(fn, "w");
    for (guint i = 0; f && i < nodes->len; i++) {
        node_t *n = &g_array_index(nodes, node_t, i);
        fprintf(f, "%u %u %x\n", i, n->parent, n->target);
    }
    if (f) fclose(f);
    snprintf(fn, sizeof fn, "%s.flame", prefix);
    f = fopen(fn, "w");
    if (!f) return;
    fprintf(stderr, "flame: %llu loads from flash, %llu missed\n", (unsigned long long)data_load, (unsigned long long)data_miss);
    fprintf(f, "# resyncs %llu unattributed %llu cycles %llu insns %llu stall %llu\n", (unsigned long long)resyncs,
            (unsigned long long)unacc_cyc, (unsigned long long)tot_cyc, (unsigned long long)tot_ins, (unsigned long long)tot_stall);
    GList *keys = g_list_sort(g_hash_table_get_keys(accs), cmp_key);
    for (GList *k = keys; k; k = k->next) {
        uint64_t key = GPOINTER_TO_SIZE(k->data);
        acc_t *c = g_hash_table_lookup(accs, k->data);
        tb_t *t = g_ptr_array_index(tbs, (guint)(key & 0xffffffffu));
        fprintf(f, "%u %llx %llu %llu %llu\n", (unsigned)(key >> 32), (unsigned long long)t->a[0], (unsigned long long)c->cyc,
                (unsigned long long)c->insns, (unsigned long long)c->stall);
    }
    g_list_free(keys);
    fclose(f);
    fclose(cyc_f);
}

static void at_exit(void *ud)
{
    (void)ud;
    char fn[300];
    snprintf(fn, sizeof fn, "%s.pc", prefix);
    FILE *f = fopen(fn, "w");
    for (guint i = 0; f && i < tbs->len; i++) {
        tb_t *t = g_ptr_array_index(tbs, i);
        if (!t->count) continue;
        fprintf(f, "%llu", (unsigned long long)t->count);
        for (int k = 0; k < t->n; k++) fprintf(f, " %llx", (unsigned long long)t->a[k]);
        fputc('\n', f);
    }
    if (f) fclose(f);
    fclose(frames_f);
    if (flame) write_flame();
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv)
{
    (void)info;
    tbs = g_ptr_array_new();
    touched = g_ptr_array_new();
    for (int i = 0; i < argc; i++) {
        if (!strncmp(argv[i], "start=", 6)) start_a = strtoull(argv[i] + 6, 0, 16);
        else if (!strncmp(argv[i], "end=", 4)) end_a = strtoull(argv[i] + 4, 0, 16);
        else if (!strncmp(argv[i], "skip=", 5)) skip = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "spike=", 6)) spike = strtoull(argv[i] + 6, 0, 10);
        else if (!strncmp(argv[i], "flame=", 6)) flame = atoi(argv[i] + 6);
        else if (!strncmp(argv[i], "kb=", 3)) nsets = (uint32_t)atoi(argv[i] + 3) * 64u;
        else if (!strncmp(argv[i], "miss=", 5)) miss_pen = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "seq=", 4)) seq_pen = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "repl=", 5)) repl_rand = !strcmp(argv[i] + 5, "random");
        else if (!strncmp(argv[i], "taken=", 6)) taken_pen = atoi(argv[i] + 6);
        else if (!strncmp(argv[i], "prefix=", 7)) snprintf(prefix, sizeof prefix, "%s", argv[i] + 7);
    }
    char fn[300];
    snprintf(fn, sizeof fn, "%s.frames", prefix);
    frames_f = fopen(fn, "w");
    if (!frames_f) return -1;
    if (flame) {
        snprintf(fn, sizeof fn, "%s.cyc", prefix);
        cyc_f = fopen(fn, "w");
        if (!cyc_f) return -1;
        nodes = g_array_new(FALSE, TRUE, sizeof(node_t));
        node_t z = { 0, 0 };
        g_array_append_val(nodes, z);    /* 0: the draw */
        g_array_append_val(nodes, z);    /* 1: unattributed */
        node_idx = g_hash_table_new(g_direct_hash, g_direct_equal);
        accs = g_hash_table_new(g_direct_hash, g_direct_equal);
    }
    qemu_plugin_register_vcpu_tb_trans_cb(id, on_translate, NULL);
    qemu_plugin_register_atexit_cb(id, at_exit, NULL);
    return 0;
}
