// A QEMU TCG plug-in (API version 1, QEMU 7.2): counts guest instructions per translated block and, every time the
// guest runs the block at `mark`, writes the blocks that ran since the last mark: address, instructions run, and the
// block's length. The plug-in API is declared here, as the toolchain image has QEMU without its headers.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint64_t qemu_plugin_id_t;
typedef struct qemu_info_t qemu_info_t;
struct qemu_plugin_tb;
enum qemu_plugin_cb_flags { QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_CB_R_REGS, QEMU_PLUGIN_CB_RW_REGS };
enum qemu_plugin_op { QEMU_PLUGIN_INLINE_ADD_U64 };
typedef void (*tb_trans_cb) (qemu_plugin_id_t, struct qemu_plugin_tb*);
typedef void (*udata_cb) (unsigned int, void*);
typedef void (*atexit_cb) (qemu_plugin_id_t, void*);
void qemu_plugin_register_vcpu_tb_trans_cb (qemu_plugin_id_t, tb_trans_cb);
void qemu_plugin_register_vcpu_tb_exec_cb (struct qemu_plugin_tb*, udata_cb, enum qemu_plugin_cb_flags, void*);
void qemu_plugin_register_vcpu_tb_exec_inline (struct qemu_plugin_tb*, enum qemu_plugin_op, void*, uint64_t);
size_t qemu_plugin_tb_n_insns (const struct qemu_plugin_tb*);
uint64_t qemu_plugin_tb_vaddr (const struct qemu_plugin_tb*);
void qemu_plugin_register_atexit_cb (qemu_plugin_id_t, atexit_cb, void*);

__attribute__ ((visibility ("default"))) int qemu_plugin_version = 1;

struct rec { uint64_t vaddr, count, last, n; struct rec* next; };
static struct rec* recs;
static uint64_t total, markAddr;
static FILE* out;

static void dump (void)
{
    fprintf (out, "M %llu\n", (unsigned long long) total);
    for (struct rec* r = recs; r; r = r->next)
        if (r->count != r->last)
        {
            fprintf (out, "%llx %llu %llu\n", (unsigned long long) r->vaddr, (unsigned long long) (r->count - r->last), (unsigned long long) r->n);
            r->last = r->count;
        }
    fprintf (out, "E\n");
}
static void onMark (unsigned int cpu, void* u) { (void) cpu, (void) u; dump(); }
static void onTb (qemu_plugin_id_t id, struct qemu_plugin_tb* tb)
{
    (void) id;
    struct rec* r = calloc (1, sizeof *r);
    r->vaddr = qemu_plugin_tb_vaddr (tb);
    r->next = recs, recs = r;
    const uint64_t n = qemu_plugin_tb_n_insns (tb);
    r->n = n;
    qemu_plugin_register_vcpu_tb_exec_inline (tb, QEMU_PLUGIN_INLINE_ADD_U64, &r->count, n);
    qemu_plugin_register_vcpu_tb_exec_inline (tb, QEMU_PLUGIN_INLINE_ADD_U64, &total, n);
    if ((r->vaddr & ~1ull) == (markAddr & ~1ull))
        qemu_plugin_register_vcpu_tb_exec_cb (tb, onMark, QEMU_PLUGIN_CB_NO_REGS, NULL);
}
static void onExit (qemu_plugin_id_t id, void* u) { (void) id, (void) u; dump(); fclose (out); }

__attribute__ ((visibility ("default")))
int qemu_plugin_install (qemu_plugin_id_t id, const qemu_info_t* info, int argc, char** argv)
{
    (void) info;
    const char* path = "insncount.txt";
    for (int i = 0; i < argc; ++i)
    {
        if (strncmp (argv[i], "mark=", 5) == 0) markAddr = strtoull (argv[i] + 5, NULL, 16);
        if (strncmp (argv[i], "out=", 4) == 0) path = argv[i] + 4;
    }
    out = fopen (path, "w");
    if (! out) return -1;
    qemu_plugin_register_vcpu_tb_trans_cb (id, onTb);
    qemu_plugin_register_atexit_cb (id, onExit, NULL);
    return 0;
}
