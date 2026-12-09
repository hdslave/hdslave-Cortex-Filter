// A QEMU TCG plug-in (API version 1, QEMU 7.2, linux-user, one guest thread) for callbacks.cpp: what each process
// call between the guest's bench_begin and bench_end costs. The plug-in API is declared here, as the toolchain image
// has QEMU without its headers.
//   mode=count   instructions per callback, counted a translated block at a time (fast)
//   mode=model   instructions, and both L1 caches of the unit's Cortex-A9 as a model: 32 KiB, four ways, 32-byte
//                lines, least recently used. Two readings for each cache, per callback: the lines it touched (what it
//                fills when everything else the sampler ran in between has pushed the plug-in out) and its misses when
//                only the plug-in's own callbacks ever use the cache (what it cannot keep even undisturbed). A unit
//                lies between the two. Stores are taken to fill a line as loads do; prefetch is not modelled.
// Arguments: begin=HEX end=HEX out=FILE [at=N]. The file gets a line per callback ("C index instructions data-lines
// code-lines data-misses code-misses"; count leaves the last four 0), and in model mode every instruction's count
// inside the callbacks ("P address count") and, for callback N, each line it touched ("D|I line accesses first-pc").
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint64_t qemu_plugin_id_t;
typedef struct qemu_info_t qemu_info_t;
typedef uint32_t qemu_plugin_meminfo_t;
struct qemu_plugin_tb;
struct qemu_plugin_insn;
enum qemu_plugin_cb_flags { QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_CB_R_REGS, QEMU_PLUGIN_CB_RW_REGS };
enum qemu_plugin_mem_rw { QEMU_PLUGIN_MEM_R = 1, QEMU_PLUGIN_MEM_W, QEMU_PLUGIN_MEM_RW };
enum qemu_plugin_op { QEMU_PLUGIN_INLINE_ADD_U64 };
typedef void (*tb_trans_cb) (qemu_plugin_id_t, struct qemu_plugin_tb*);
typedef void (*udata_cb) (unsigned int, void*);
typedef void (*mem_cb) (unsigned int, qemu_plugin_meminfo_t, uint64_t, void*);
typedef void (*atexit_cb) (qemu_plugin_id_t, void*);
void qemu_plugin_register_vcpu_tb_trans_cb (qemu_plugin_id_t, tb_trans_cb);
void qemu_plugin_register_vcpu_tb_exec_inline (struct qemu_plugin_tb*, enum qemu_plugin_op, void*, uint64_t);
void qemu_plugin_register_vcpu_insn_exec_cb (struct qemu_plugin_insn*, udata_cb, enum qemu_plugin_cb_flags, void*);
void qemu_plugin_register_vcpu_mem_cb (struct qemu_plugin_insn*, mem_cb, enum qemu_plugin_cb_flags, enum qemu_plugin_mem_rw, void*);
size_t qemu_plugin_tb_n_insns (const struct qemu_plugin_tb*);
struct qemu_plugin_insn* qemu_plugin_tb_get_insn (const struct qemu_plugin_tb*, size_t);
uint64_t qemu_plugin_insn_vaddr (const struct qemu_plugin_insn*);
size_t qemu_plugin_insn_size (const struct qemu_plugin_insn*);
unsigned int qemu_plugin_mem_size_shift (qemu_plugin_meminfo_t);
void qemu_plugin_register_atexit_cb (qemu_plugin_id_t, atexit_cb, void*);

__attribute__ ((visibility ("default"))) int qemu_plugin_version = 1;

enum { lineBits = 5, sets = 256, ways = 4, seenSize = 1 << 16 };
struct way { uint32_t line; uint64_t age; };
struct cache { struct way set[sets][ways]; uint64_t age; };
struct seen { uint32_t line, epoch, count, pc; };
struct insn { uint64_t vaddr, count; uint32_t size; struct insn* next; };
struct row { uint64_t insns; uint32_t dLines, iLines, dMiss, iMiss; };

static struct cache dataCache, codeCache;
static struct seen dataSeen[seenSize], codeSeen[seenSize];
static struct insn* insns;
static struct row* rows;
static size_t rowCount, rowRoom;
static struct row now;
static uint64_t total, startTotal, beginPc, endPc, dumpAt = UINT64_MAX;
static uint32_t epoch, pcNow;
static bool model, inside, broken;
static FILE* out;

static bool missed (struct cache* c, uint32_t line)
{
    struct way* set = c->set[line % sets];
    struct way* oldest = set;
    ++c->age;
    for (int i = 0; i < ways; ++i)
    {
        if (set[i].age != 0 && set[i].line == line)
        {
            set[i].age = c->age;
            return false;
        }
        if (set[i].age < oldest->age)
            oldest = &set[i];
    }
    oldest->line = line, oldest->age = c->age;
    return true;
}

// Whether the line is new to this callback.
static bool first (struct seen* table, uint32_t line)
{
    uint32_t at = (line * 2654435761u) >> 16;
    for (;; at = (at + 1) % seenSize)
    {
        struct seen* s = &table[at];
        if (s->epoch == epoch && s->line == line)
        {
            ++s->count;
            return false;
        }
        if (s->epoch != epoch)
        {
            s->line = line, s->epoch = epoch, s->count = 1, s->pc = pcNow;
            return true;
        }
    }
}

static void dumpLines (const char* kind, const struct seen* table)
{
    for (size_t i = 0; i < seenSize; ++i)
        if (table[i].epoch == epoch)
            fprintf (out, "%s %x %u %x\n", kind, table[i].line << lineBits, table[i].count, table[i].pc);
}

static void onMark (unsigned int cpu, void* begin)
{
    (void) cpu;
    if ((begin != NULL) == inside)
        broken = true;
    inside = begin != NULL;
    if (inside)
    {
        ++epoch;
        memset (&now, 0, sizeof now);
        startTotal = total;
        return;
    }
    if (! model)
        now.insns = total - startTotal;
    if (rowCount == rowRoom)
        rows = realloc (rows, (rowRoom = rowRoom ? rowRoom * 2 : 4096) * sizeof *rows);
    if (rowCount == dumpAt)
        dumpLines ("D", dataSeen), dumpLines ("I", codeSeen);
    rows[rowCount++] = now;
}

static void onInsn (unsigned int cpu, void* data)
{
    (void) cpu;
    if (! inside)
        return;
    struct insn* in = data;
    ++in->count, ++now.insns;
    pcNow = (uint32_t) in->vaddr;
    const uint32_t line = (uint32_t) (in->vaddr >> lineBits), last = (uint32_t) ((in->vaddr + in->size - 1) >> lineBits);
    for (uint32_t l = line; l <= last; ++l)
    {
        now.iMiss += missed (&codeCache, l);
        now.iLines += first (codeSeen, l);
    }
}

static void onMem (unsigned int cpu, qemu_plugin_meminfo_t info, uint64_t addr, void* data)
{
    (void) cpu, (void) data;
    if (! inside)
        return;
    const uint64_t end = addr + (UINT64_C (1) << qemu_plugin_mem_size_shift (info)) - 1;
    for (uint64_t l = addr >> lineBits; l <= end >> lineBits; ++l)
    {
        now.dMiss += missed (&dataCache, (uint32_t) l);
        now.dLines += first (dataSeen, (uint32_t) l);
    }
}

static void onTb (qemu_plugin_id_t id, struct qemu_plugin_tb* tb)
{
    (void) id;
    const size_t n = qemu_plugin_tb_n_insns (tb);
    if (! model)
        qemu_plugin_register_vcpu_tb_exec_inline (tb, QEMU_PLUGIN_INLINE_ADD_U64, &total, n);
    for (size_t i = 0; i < n; ++i)
    {
        struct qemu_plugin_insn* in = qemu_plugin_tb_get_insn (tb, i);
        const uint64_t pc = qemu_plugin_insn_vaddr (in);
        if (pc == beginPc || pc == endPc)
            qemu_plugin_register_vcpu_insn_exec_cb (in, onMark, QEMU_PLUGIN_CB_NO_REGS, pc == beginPc ? &beginPc : NULL);
        if (! model)
            continue;
        struct insn* rec = calloc (1, sizeof *rec);
        rec->vaddr = pc, rec->size = (uint32_t) qemu_plugin_insn_size (in);
        rec->next = insns, insns = rec;
        qemu_plugin_register_vcpu_insn_exec_cb (in, onInsn, QEMU_PLUGIN_CB_NO_REGS, rec);
        qemu_plugin_register_vcpu_mem_cb (in, onMem, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, NULL);
    }
}

static void onExit (qemu_plugin_id_t id, void* data)
{
    (void) id, (void) data;
    if (broken || inside)
        fprintf (out, "BROKEN the marks did not pair\n");
    for (size_t i = 0; i < rowCount; ++i)
        fprintf (out, "C %zu %llu %u %u %u %u\n", i, (unsigned long long) rows[i].insns, rows[i].dLines, rows[i].iLines, rows[i].dMiss, rows[i].iMiss);
    for (struct insn* in = insns; in != NULL; in = in->next)
        if (in->count != 0)
            fprintf (out, "P %llx %llu\n", (unsigned long long) in->vaddr, (unsigned long long) in->count);
    fclose (out);
}

__attribute__ ((visibility ("default")))
int qemu_plugin_install (qemu_plugin_id_t id, const qemu_info_t* info, int argc, char** argv)
{
    (void) info;
    const char* path = NULL;
    for (int i = 0; i < argc; ++i)
    {
        if (strncmp (argv[i], "begin=", 6) == 0) beginPc = strtoull (argv[i] + 6, NULL, 16) & ~UINT64_C (1);
        if (strncmp (argv[i], "end=", 4) == 0) endPc = strtoull (argv[i] + 4, NULL, 16) & ~UINT64_C (1);
        if (strncmp (argv[i], "out=", 4) == 0) path = argv[i] + 4;
        if (strncmp (argv[i], "at=", 3) == 0) dumpAt = strtoull (argv[i] + 3, NULL, 10);
        if (strcmp (argv[i], "mode=model") == 0) model = true;
    }
    if (beginPc == 0 || endPc == 0 || beginPc == endPc || path == NULL)
        return -1;
    out = fopen (path, "w");
    if (out == NULL)
        return -1;
    qemu_plugin_register_vcpu_tb_trans_cb (id, onTb);
    qemu_plugin_register_atexit_cb (id, onExit, NULL);
    return 0;
}
