#define _GNU_SOURCE
#ifndef GC_THREADS
#define GC_THREADS
#endif
#include "runtime.h"
#include "runtime_arena.h"

#include <gc.h>
#include <gc/gc_mark.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

/* BEAM-inspired actor runtime.
 *
 * Tash processes are stackful green processes scheduled onto a pool of
 * pthread scheduler workers. Each process has its own stack and mailbox;
 * messages are copied. A process parks on receive/sleep/yield and a scheduler
 * worker switches to the next runnable process with a compact context switch.
 *
 * Failure handling mirrors the core Erlang process model: panics and uncaught
 * exceptions terminate only the current worker process, monitors receive
 * DOWN messages, links propagate abnormal exits (or deliver EXIT messages
 * when trap_exit is enabled), and process-local try/rescue state travels with
 * the process across scheduler threads.
 *
 * The Boehm collector is shared and conservative. Suspended process stacks are
 * scanned through a custom push-other-roots callback from their saved stack
 * pointer, while the worker's GC stack bottom is switched for the active
 * process. Process stacks come from page-backed arenas (one VMA per arena),
 * use compact 72-byte contexts, and are returned with MADV_DONTNEED on exit.
 */

#if defined(__x86_64__)
typedef struct TashContext {
    void *rbx;
    void *rbp;
    void *r12;
    void *r13;
    void *r14;
    void *r15;
    void *rsp;
    void *rip;
    uint32_t mxcsr;
    uint16_t fcw;
    uint16_t pad;
} TashContext;

extern void tash_ctx_switch(TashContext *from, TashContext *to);
__asm__(
    ".text\n"
    ".globl tash_ctx_switch\n"
    ".type tash_ctx_switch,@function\n"
    "tash_ctx_switch:\n"
    "movq %rbx, 0(%rdi)\n"
    "movq %rbp, 8(%rdi)\n"
    "movq %r12, 16(%rdi)\n"
    "movq %r13, 24(%rdi)\n"
    "movq %r14, 32(%rdi)\n"
    "movq %r15, 40(%rdi)\n"
    "movq %rsp, 48(%rdi)\n"
    "leaq 1f(%rip), %rax\n"
    "movq %rax, 56(%rdi)\n"
    "stmxcsr 64(%rdi)\n"
    "fnstcw 68(%rdi)\n"
    "movq 0(%rsi), %rbx\n"
    "movq 8(%rsi), %rbp\n"
    "movq 16(%rsi), %r12\n"
    "movq 24(%rsi), %r13\n"
    "movq 32(%rsi), %r14\n"
    "movq 40(%rsi), %r15\n"
    "ldmxcsr 64(%rsi)\n"
    "fldcw 68(%rsi)\n"
    "movq 48(%rsi), %rsp\n"
    "movq 56(%rsi), %rax\n"
    "jmp *%rax\n"
    "1:\n"
    "ret\n"
    ".size tash_ctx_switch, .-tash_ctx_switch\n"
);
#else
typedef struct TashContext {
    ucontext_t uc;
} TashContext;
#endif

#define PROCESS_STACK_DEFAULT_KB 64
#define PROCESS_STACK_MAX_KB 1024
#define PROCESS_STACK_RESERVED_DEFAULT_KB 64
#define PROCESS_STACK_RESERVED_MAX_KB 16384
#define PROCESS_STACK_HEADROOM 8192
#define PROCESS_REDUCTIONS_DEFAULT 16000
#define PROCESS_MAX_DEFAULT 100000

#define MSG_KIND_STRING 0
#define MSG_KIND_TERM 1

typedef struct TashMessage {
    int kind;
    void *value;
    struct TashMessage *next;
} TashMessage;

typedef enum TashProcessState {
    PST_NEW = 0,
    PST_RUNNING,
    PST_RUNNABLE,
    PST_WAITING,
    PST_PARKING,
    PST_YIELDING,
    PST_DEAD
} TashProcessState;

typedef enum TashWaitKind {
    WAIT_NONE = 0,
    WAIT_RECEIVE,
    WAIT_RECEIVE_TIMEOUT,
    WAIT_SLEEP,
    WAIT_IO,
    WAIT_BLOCK
} TashWaitKind;

typedef struct TashIoWaiter {
    int fd;
    short events;
    int64_t target_pid;
    int64_t deadline_ms;
    int has_deadline;
    int result;
    struct TashIoWaiter *next;
} TashIoWaiter;

typedef struct TashDictEntry {
    char *key;
    int64_t key_len;
    void *value;
    struct TashDictEntry *next;
} TashDictEntry;

typedef struct TashTimer {
    int64_t id;
    int64_t target_pid;
    int64_t deadline_ms;
    void *message;
    struct TashTimer *next;
} TashTimer;


typedef struct TashStackArena {
    size_t slot_size;
    size_t slot_count;
    unsigned char *used;
    char *memory;
    struct TashStackArena *next;
} TashStackArena;

typedef struct TashArena {
    TashArenaChunk **list;
    size_t count;
    size_t cap;
    TashArenaChunk *cur;
} TashArena;

#define TASH_ARENA_CHUNK_MIN (1024u * 1024u)

typedef struct TashProcess {
    int64_t pid;
    int is_main;
    int active;
    int state;
    int wake_pending;
    int wait_kind;
    int64_t deadline_ms;
    int reductions;
    int has_deadline;
    int failed;
    int pending_fail;
    int trap_exit;
    int in_run_queue;
    int cleanup_done;
    int keep_for_waiter;
    int dirty;
    int io_result;
    int block_done;
    int stack_overflow;
    int fail_on_scheduler;
    int normal_exit;
    void (*cleanup_fn)(void *, int);
    void *cleanup_arg;
    void *start_proc;
    void *exc_state;
    void *exit_reason;
    void *pending_fail_reason;
    void *stack_low;
    uintptr_t stack_peak_low;
    TashStackArena *stack_arena;
    size_t stack_slot_index;
    size_t stack_size;
    size_t stack_limit;
    uintptr_t stack_guard;
    void *stack_save;
    size_t stack_save_len;
    char *name;
    TashDictEntry *dict;
    TashOwned *owned_blocks;
    TashArena *arena;
    void **gc_hold;
    int gc_hold_count;
    int gc_hold_cap;
    TashContext ctx;
    TashMessage *mail_head;
    TashMessage *mail_tail;
    struct TashProcess *next_all;
    struct TashProcess *next_run;
} TashProcess;

typedef struct TashScheduler {
    TashContext ctx;
    void *gc_stack_base;
} TashScheduler;

typedef struct TashMonitor {
    int64_t watcher_pid;
    int64_t target_pid;
    int64_t ref;
    int structured;
    struct TashMonitor *next;
} TashMonitor;

typedef struct TashLink {
    int64_t a;
    int64_t b;
    struct TashLink *next;
} TashLink;

typedef struct TashFunEntry {
    char *name;
    int64_t name_len;
    void *proc;
    struct TashFunEntry *next;
} TashFunEntry;

typedef struct TashBlockJob {
    int64_t (*fn)(void *);
    void *arg;
    int64_t ret;
    int done;
    struct TashProcess *waiter;
    struct TashBlockJob *next;
} TashBlockJob;

typedef struct TashProcMap {
    TashProcess **slots;
    unsigned char *state;
    size_t cap;
    size_t count;
    size_t used;
} TashProcMap;

static pthread_mutex_t g_conc_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_conc_cond = PTHREAD_COND_INITIALIZER;
static pthread_cond_t g_sched_cond = PTHREAD_COND_INITIALIZER;
static pthread_cond_t g_dirty_cond = PTHREAD_COND_INITIALIZER;
static pthread_cond_t g_block_cond = PTHREAD_COND_INITIALIZER;
static pthread_cond_t g_timer_cond = PTHREAD_COND_INITIALIZER;
static pthread_cond_t g_io_cond = PTHREAD_COND_INITIALIZER;

static int g_conc_initialized = 0;
static int g_next_pid = 2;
static TashProcess *g_processes = NULL;
static TashProcMap g_proc_map = { NULL, NULL, 0, 0, 0 };
static TashProcess *g_run_head[2] = { NULL, NULL };
static TashProcess *g_run_tail[2] = { NULL, NULL };
static int g_dirty_started = 0;
static TashIoWaiter *g_io_waiters = NULL;
static int g_io_started = 0;
static int g_io_wake[2] = { -1, -1 };
static pthread_t g_io_thread;
static TashMonitor *g_monitors = NULL;
static int64_t g_next_monitor_ref = 1;
static TashLink *g_links = NULL;
static TashFunEntry *g_fun_registry = NULL;
static TashBlockJob *g_block_head = NULL;
static TashBlockJob *g_block_tail = NULL;
static int g_block_started = 0;
static int g_block_workers = 0;
static TashTimer *g_timers = NULL;
static int64_t g_next_timer_id = 1;
static int g_process_count = 0;
static int g_max_processes = PROCESS_MAX_DEFAULT;
static TashProcess g_main_process;
static pthread_t g_main_thread;
static int g_main_thread_set = 0;
static int g_main_initialized = 0;
static int g_scheduler_count = 0;
static int g_timer_started = 0;
static int g_push_roots_installed = 0;
static GC_push_other_roots_proc g_prev_push_other_roots = NULL;
static TashStackArena *g_stack_arenas = NULL;
static pthread_mutex_t g_stack_lock = PTHREAD_MUTEX_INITIALIZER;

static _Thread_local TashProcess *tls_process = NULL;
_Thread_local TashArenaChunk *tash_arena_fast_cur = NULL;
_Thread_local int *tash_tick_reductions = NULL;
_Thread_local uintptr_t tash_tick_stack_guard = 0;
_Thread_local uintptr_t *tash_tick_peak = NULL;
_Thread_local int *tash_tick_pending_fail = NULL;
static TashOwned *g_orphan_owned = NULL;
static _Thread_local TashScheduler *tls_scheduler = NULL;
static TashArenaChunk *g_arena_pool = NULL;
static int g_arena_pool_count = 0;
static pthread_mutex_t g_arena_pool_lock = PTHREAD_MUTEX_INITIALIZER;

static inline void arena_fast_sync(TashProcess *p) {
    tash_arena_fast_cur = (p != NULL && p->arena != NULL) ? p->arena->cur : NULL;
}

static void *worker_loop(void *arg);
static void tash_arena_free_all(TashArena *a);
static void ets_cleanup_owner(int64_t pid);
static void *timer_loop(void *arg);
static void *io_poller_loop(void *arg);
static void *block_worker_loop(void *arg);
static void check_pending_fail(TashProcess *p);
static void ensure_io_poller_locked(void);
static int enqueue_message_locked(TashProcess *target, void *message);
static void mark_process_dead_locked(TashProcess *p, const char *reason, int64_t reason_len,
                                    int failed, int current_thread);
static void notify_links_locked(TashProcess *dying, const char *reason, int64_t reason_len, int failed);
void tash_process_exit_self_raw(void *reason);
static void process_trampoline(void);
static void process_ctx_init(TashContext *ctx, void *stack_low, void *stack_high, void (*entry)(void));
static void process_ctx_switch(TashContext *from, TashContext *to);
static void process_suspend_to_scheduler(TashProcess *p);

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

static const char *str_data_safe(void *s) {
    return s != NULL ? tash_str_data(s) : "";
}

static int64_t str_len_safe(void *s) {
    return s != NULL ? tash_str_len(s) : 0;
}

static void *copy_string_value(void *s) {
    const char *data = str_data_safe(s);
    int64_t len = str_len_safe(s);
    return tash_str_new_gc(data, len);
}

static int reason_is_normal(const char *reason, int64_t len) {
    return len == 6 && memcmp(reason, "normal", 6) == 0;
}

static int reason_is_kill(const char *reason, int64_t len) {
    return len == 4 && memcmp(reason, "kill", 4) == 0;
}

static size_t proc_map_hash(int64_t pid) {
    uint64_t x = (uint64_t)pid;
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ULL;
    x ^= x >> 33;
    return (size_t)x;
}

static int proc_map_ensure_locked(void) {
    if (g_proc_map.cap != 0 && g_proc_map.used * 10 < g_proc_map.cap * 7) return 1;
    size_t cap = g_proc_map.cap == 0 ? 1024 : g_proc_map.cap;
    while ((g_proc_map.count + 1) * 10 >= cap * 7) cap *= 2;
    TashProcess **slots = (TashProcess **)calloc(cap, sizeof(TashProcess *));
    unsigned char *state = (unsigned char *)calloc(cap, 1);
    if (slots == NULL || state == NULL) {
        free(slots);
        free(state);
        return 0;
    }
    for (size_t i = 0; i < g_proc_map.cap; i++) {
        if (g_proc_map.state[i] != 1) continue;
        TashProcess *p = g_proc_map.slots[i];
        size_t idx = proc_map_hash(p->pid) & (cap - 1);
        while (state[idx] == 1) idx = (idx + 1) & (cap - 1);
        slots[idx] = p;
        state[idx] = 1;
    }
    free(g_proc_map.slots);
    free(g_proc_map.state);
    g_proc_map.slots = slots;
    g_proc_map.state = state;
    g_proc_map.cap = cap;
    g_proc_map.used = g_proc_map.count;
    return 1;
}

static void proc_map_put_locked(TashProcess *p) {
    if (p == NULL) return;
    if (!proc_map_ensure_locked()) return;
    size_t mask = g_proc_map.cap - 1;
    size_t idx = proc_map_hash(p->pid) & mask;
    size_t first_tomb = (size_t)-1;
    for (;;) {
        if (g_proc_map.state[idx] == 0) {
            if (first_tomb != (size_t)-1) idx = first_tomb;
            g_proc_map.slots[idx] = p;
            g_proc_map.state[idx] = 1;
            g_proc_map.count++;
            if (first_tomb == (size_t)-1) g_proc_map.used++;
            return;
        }
        if (g_proc_map.state[idx] == 1 && g_proc_map.slots[idx] == p) return;
        if (g_proc_map.state[idx] == 2 && first_tomb == (size_t)-1) first_tomb = idx;
        idx = (idx + 1) & mask;
    }
}

static void proc_map_remove_locked(int64_t pid) {
    if (g_proc_map.cap == 0) return;
    size_t mask = g_proc_map.cap - 1;
    size_t idx = proc_map_hash(pid) & mask;
    for (;;) {
        if (g_proc_map.state[idx] == 0) return;
        if (g_proc_map.state[idx] == 1 && g_proc_map.slots[idx]->pid == pid) {
            g_proc_map.slots[idx] = NULL;
            g_proc_map.state[idx] = 2;
            if (g_proc_map.count > 0) g_proc_map.count--;
            return;
        }
        idx = (idx + 1) & mask;
    }
}

static TashProcess *find_process_locked(int64_t pid) {
    if (g_proc_map.cap == 0) return NULL;
    size_t mask = g_proc_map.cap - 1;
    size_t idx = proc_map_hash(pid) & mask;
    for (;;) {
        if (g_proc_map.state[idx] == 0) return NULL;
        if (g_proc_map.state[idx] == 1 && g_proc_map.slots[idx]->pid == pid) {
            return g_proc_map.slots[idx];
        }
        idx = (idx + 1) & mask;
    }
}

static TashProcess *find_name_locked(const char *name) {
    TashProcess *p = g_processes;
    while (p != NULL) {
        if (p->active && p->state != PST_DEAD && p->name != NULL && strcmp(p->name, name) == 0) {
            return p;
        }
        p = p->next_all;
    }
    return NULL;
}

static void enqueue_run_locked(TashProcess *p) {
    if (p == NULL || p->in_run_queue) return;
    int q = p->dirty ? 1 : 0;
    p->in_run_queue = 1;
    p->next_run = NULL;
    if (g_run_tail[q] == NULL) {
        g_run_head[q] = p;
        g_run_tail[q] = p;
    } else {
        g_run_tail[q]->next_run = p;
        g_run_tail[q] = p;
    }
    pthread_cond_signal(q ? &g_dirty_cond : &g_sched_cond);
}

static TashProcess *dequeue_run_locked(int q) {
    TashProcess *p = g_run_head[q];
    if (p == NULL) return NULL;
    g_run_head[q] = p->next_run;
    if (g_run_head[q] == NULL) g_run_tail[q] = NULL;
    p->next_run = NULL;
    p->in_run_queue = 0;
    return p;
}

static void mailbox_append_locked(TashProcess *p, void *value, int kind) {
    TashMessage *m = (TashMessage *)GC_MALLOC(sizeof(TashMessage));
    if (m == NULL) abort();
    m->kind = kind;
    m->value = value;
    m->next = NULL;
    if (p->mail_tail == NULL) {
        p->mail_head = m;
        p->mail_tail = m;
    } else {
        p->mail_tail->next = m;
        p->mail_tail = m;
    }
}

static void mailbox_prepend_list_locked(TashProcess *p, TashMessage *head, TashMessage *tail) {
    if (head == NULL) return;
    tail->next = p->mail_head;
    p->mail_head = head;
    if (p->mail_tail == NULL) p->mail_tail = tail;
}

static TashMessage *mailbox_pop_node_locked(TashProcess *p);

static void *mailbox_pop_kind_locked(TashProcess *p, int kind) {
    TashMessage *skipped_head = NULL;
    TashMessage *skipped_tail = NULL;
    for (;;) {
        TashMessage *m = mailbox_pop_node_locked(p);
        if (m == NULL) break;
        if (m->kind == kind) {
            void *value = m->value;
            mailbox_prepend_list_locked(p, skipped_head, skipped_tail);
            return value;
        }
        m->next = NULL;
        if (skipped_tail == NULL) {
            skipped_head = m;
            skipped_tail = m;
        } else {
            skipped_tail->next = m;
            skipped_tail = m;
        }
    }
    mailbox_prepend_list_locked(p, skipped_head, skipped_tail);
    return NULL;
}

static TashMessage *mailbox_pop_node_locked(TashProcess *p) {
    TashMessage *m = p->mail_head;
    if (m == NULL) return NULL;
    p->mail_head = m->next;
    if (p->mail_head == NULL) p->mail_tail = NULL;
    m->next = NULL;
    return m;
}

static void *make_prefixed_message(const char *prefix, const char *reason, int64_t reason_len) {
    int64_t plen = (int64_t)strlen(prefix);
    int64_t total = plen + reason_len;
    char *buf = (char *)malloc((size_t)total + 1);
    if (buf == NULL) return tash_str_empty();
    memcpy(buf, prefix, (size_t)plen);
    if (reason_len > 0) memcpy(buf + plen, reason, (size_t)reason_len);
    buf[total] = '\0';
    void *message = tash_str_new_gc(buf, total);
    free(buf);
    return message;
}

static void mailbox_notify_locked(TashProcess *target) {
    if (target->is_main) {
        pthread_cond_broadcast(&g_conc_cond);
    } else if (target->state == PST_WAITING) {
        target->state = PST_RUNNABLE;
        enqueue_run_locked(target);
        pthread_cond_broadcast(&g_conc_cond);
    } else if (target->state == PST_PARKING) {
        if (target->wait_kind != WAIT_IO) target->wake_pending = 1;
        pthread_cond_broadcast(&g_conc_cond);
    } else {
        pthread_cond_broadcast(&g_conc_cond);
    }
}

static int enqueue_message_locked(TashProcess *target, void *message) {
    if (target == NULL || !target->active || target->state == PST_DEAD) return 0;
    void *copy = copy_string_value(message);
    mailbox_append_locked(target, copy, MSG_KIND_STRING);
    mailbox_notify_locked(target);
    return 1;
}

static int enqueue_term_message_locked(TashProcess *target, int64_t term) {
    if (target == NULL || !target->active || target->state == PST_DEAD) return 0;
    void *copy = tash_term_clone((void *)(intptr_t)term);
    if (copy == NULL) return 0;
    mailbox_append_locked(target, copy, MSG_KIND_TERM);
    mailbox_notify_locked(target);
    return 1;
}

static void enqueue_prefixed_message_locked(TashProcess *target, const char *prefix,
                                            const char *reason, int64_t reason_len) {
    if (target == NULL || !target->active || target->state == PST_DEAD) return;
    void *message = make_prefixed_message(prefix, reason, reason_len);
    (void)enqueue_message_locked(target, message);
}

static int64_t term_atom_cstr(const char *text) {
    return tash_term_atom(tash_str_new_gc(text, (int64_t)strlen(text)));
}

static int64_t term_down_map(int64_t ref, int64_t pid, const char *reason, int64_t reason_len) {
    int64_t term = tash_term_map_new();
    if (term <= 0) return 0;
    (void)tash_term_map_put(term, term_atom_cstr("event"), term_atom_cstr("DOWN"));
    (void)tash_term_map_put(term, term_atom_cstr("ref"), tash_term_int(ref));
    (void)tash_term_map_put(term, term_atom_cstr("pid"), tash_term_pid(pid));
    (void)tash_term_map_put(term, term_atom_cstr("reason"),
                            tash_term_string(tash_str_new_gc(reason, reason_len)));
    return term;
}

static void notify_monitors_locked(TashProcess *target, const char *reason, int64_t reason_len) {
    if (target == NULL) return;
    if (reason == NULL || reason_len <= 0) {
        reason = "error";
        reason_len = 5;
    }
    char prefix[64];
    int plen = snprintf(prefix, sizeof(prefix), "DOWN:%" PRId64 ":", target->pid);
    if (plen < 0) plen = 0;
    void *message = make_prefixed_message(prefix, reason, reason_len);
    TashMonitor **pp = &g_monitors;
    while (*pp != NULL) {
        TashMonitor *m = *pp;
        if (m->target_pid == target->pid) {
            *pp = m->next;
            TashProcess *watcher = find_process_locked(m->watcher_pid);
            if (watcher != NULL) {
                if (m->structured) {
                    int64_t term = term_down_map(m->ref, target->pid, reason, reason_len);
                    if (term > 0) (void)enqueue_term_message_locked(watcher, term);
                } else {
                    (void)enqueue_message_locked(watcher, message);
                }
            }
            m->next = NULL;
        } else {
            pp = &m->next;
        }
    }
}

static int links_has_locked(int64_t a, int64_t b) {
    TashLink *l = g_links;
    while (l != NULL) {
        if ((l->a == a && l->b == b) || (l->a == b && l->b == a)) return 1;
        l = l->next;
    }
    return 0;
}

static int links_add_locked(int64_t a, int64_t b) {
    if (a == b || links_has_locked(a, b)) return 1;
    TashLink *l = (TashLink *)GC_MALLOC(sizeof(TashLink));
    if (l == NULL) return 0;
    l->a = a;
    l->b = b;
    l->next = g_links;
    g_links = l;
    return 1;
}

static int links_remove_locked(int64_t a, int64_t b) {
    int removed = 0;
    TashLink **pp = &g_links;
    while (*pp != NULL) {
        TashLink *l = *pp;
        if ((l->a == a && l->b == b) || (l->a == b && l->b == a)) {
            *pp = l->next;
            l->next = NULL;
            removed = 1;
        } else {
            pp = &l->next;
        }
    }
    return removed;
}

static void set_pending_fail_locked(TashProcess *p, const char *reason, int64_t reason_len) {
    if (p == NULL || p->state == PST_DEAD) return;
    p->pending_fail = 1;
    p->pending_fail_reason = tash_str_new_gc(reason, reason_len);
}

static void remove_io_waiters_for_pid_locked(int64_t pid) {
    TashIoWaiter **pp = &g_io_waiters;
    while (*pp != NULL) {
        TashIoWaiter *w = *pp;
        if (w->target_pid == pid) {
            *pp = w->next;
            w->next = NULL;
        } else {
            pp = &w->next;
        }
    }
}

static void stack_arena_release(TashProcess *p);

static void remove_timers_for_pid_locked(int64_t pid) {
    TashTimer **pp = &g_timers;
    while (*pp != NULL) {
        TashTimer *t = *pp;
        if (t->target_pid == pid) {
            *pp = t->next;
            t->next = NULL;
        } else {
            pp = &t->next;
        }
    }
}

void tash_owned_free_list(void *list) {
    TashOwned *owned = (TashOwned *)list;
    while (owned != NULL) {
        TashOwned *next = owned->next;
        if (owned->free_fn != NULL) owned->free_fn(owned);
        owned->free_fn = NULL;
        owned->next = NULL;
        owned = next;
    }
}

void *tash_process_detach_owned(void) {
    TashProcess *p = tls_process;
    if (p == NULL) return NULL;
    void *list = p->owned_blocks;
    p->owned_blocks = NULL;
    return list;
}

int tash_process_steal_owned(void *ctx, int (*match)(void *, void *)) {
    TashProcess *p = tls_process;
    if (p == NULL || match == NULL) return 0;
    TashOwned **pp = &p->owned_blocks;
    while (*pp != NULL) {
        TashOwned *node = *pp;
        if (match(node, ctx)) {
            *pp = node->next;
            node->next = NULL;
            return 1;
        }
        pp = &node->next;
    }
    return 0;
}

static void cleanup_dead_process_locked(TashProcess *p) {
    if (p == NULL) return;
    if (p->cleanup_fn != NULL) {
        void (*fn)(void *, int) = p->cleanup_fn;
        void *arg = p->cleanup_arg;
        p->cleanup_fn = NULL;
        p->cleanup_arg = NULL;
        TashProcess *prev_proc = tls_process;
        TashArenaChunk *prev_fast = tash_arena_fast_cur;
        tls_process = p;
        arena_fast_sync(p);
        fn(arg, p->failed);
        tls_process = prev_proc;
        tash_arena_fast_cur = prev_fast;
    }
    if (p->owned_blocks != NULL) {
        TashOwned *owned = p->owned_blocks;
        p->owned_blocks = NULL;
        tash_owned_free_list(owned);
    }
    if (p->stack_low != NULL) {
        stack_arena_release(p);
    }
    p->stack_save = NULL;
    p->stack_save_len = 0;
    p->active = 0;
    p->start_proc = NULL;
    p->exc_state = NULL;
    p->dict = NULL;
    p->gc_hold = NULL;
    p->gc_hold_count = 0;
    p->gc_hold_cap = 0;
    p->mail_head = NULL;
    p->mail_tail = NULL;
    if (p->name != NULL) {
        free(p->name);
        p->name = NULL;
    }
    if (!p->failed && !p->keep_for_waiter) {
        TashProcess **pp = &g_processes;
        while (*pp != NULL) {
            if (*pp == p) {
                *pp = p->next_all;
                p->next_all = NULL;
                break;
            }
            pp = &(*pp)->next_all;
        }
        proc_map_remove_locked(p->pid);
    }
    if (p->arena != NULL) {
        TashArena *a = p->arena;
        p->arena = NULL;
        if (tash_arena_fast_cur != NULL && tls_process == p) tash_arena_fast_cur = NULL;
        tash_arena_free_all(a);
    }
    p->cleanup_done = 1;
}

static void notify_links_locked(TashProcess *dying, const char *reason, int64_t reason_len, int failed) {
    if (dying == NULL) return;
    TashProcess **targets = NULL;
    int count = 0;
    int cap = 0;
    TashLink **pp = &g_links;
    while (*pp != NULL) {
        TashLink *l = *pp;
        if (l->a == dying->pid || l->b == dying->pid) {
            int64_t other_pid = l->a == dying->pid ? l->b : l->a;
            *pp = l->next;
            l->next = NULL;
            TashProcess *other = find_process_locked(other_pid);
            if (other != NULL && other != dying && other->active && other->state != PST_DEAD) {
                if (count == cap) {
                    cap = cap == 0 ? 8 : cap * 2;
                    TashProcess **next = (TashProcess **)realloc(targets, sizeof(TashProcess *) * (size_t)cap);
                    if (next == NULL) break;
                    targets = next;
                }
                targets[count++] = other;
            }
        } else {
            pp = &l->next;
        }
    }
    char prefix[64];
    int plen = snprintf(prefix, sizeof(prefix), "EXIT:%" PRId64 ":", dying->pid);
    if (plen < 0) plen = 0;
    for (int i = 0; i < count; i++) {
        TashProcess *other = targets[i];
        if (other == NULL || !other->active || other->state == PST_DEAD) continue;
        if (other->trap_exit) {
            enqueue_prefixed_message_locked(other, prefix, reason, reason_len);
        } else if (failed) {
            mark_process_dead_locked(other, reason, reason_len, 1, 0);
        }
    }
    free(targets);
}

static void mark_process_dead_locked(TashProcess *p, const char *reason, int64_t reason_len,
                                     int failed, int current_thread) {
    if (p == NULL || p->state == PST_DEAD) return;
    if (reason == NULL || reason_len < 0) {
        reason = "error";
        reason_len = 5;
    }
    if (!current_thread && p->wait_kind == WAIT_BLOCK && !p->block_done) {
        set_pending_fail_locked(p, reason, reason_len);
        pthread_cond_broadcast(&g_conc_cond);
        return;
    }
    if (!current_thread && (p->state == PST_RUNNING || p->state == PST_PARKING ||
                            p->state == PST_YIELDING)) {
        set_pending_fail_locked(p, reason, reason_len);
        remove_io_waiters_for_pid_locked(p->pid);
        if (p->state == PST_PARKING || p->state == PST_YIELDING) {
            p->wake_pending = 1;
        }
        pthread_cond_broadcast(&g_conc_cond);
        return;
    }
    if (!current_thread && p->is_main) {
        set_pending_fail_locked(p, reason, reason_len);
        pthread_cond_broadcast(&g_conc_cond);
        return;
    }
    if (p->state != PST_DEAD && p->active && g_process_count > 0) {
        g_process_count--;
    }
    p->state = PST_DEAD;
    p->failed = failed ? 1 : 0;
    p->exit_reason = failed ? tash_str_new_gc(reason, reason_len) : NULL;
    p->has_deadline = 0;
    p->wake_pending = 0;
    p->wait_kind = WAIT_NONE;
    p->dict = NULL;
    ets_cleanup_owner(p->pid);
    remove_timers_for_pid_locked(p->pid);
    remove_io_waiters_for_pid_locked(p->pid);
    notify_monitors_locked(p, reason, reason_len);
    notify_links_locked(p, reason, reason_len, failed);
    if (!current_thread && !p->is_main) {
        enqueue_run_locked(p);
    }
    pthread_cond_broadcast(&g_conc_cond);
}

static void gc_set_stack_bottom_locked(void *base) {
    if (base == NULL) return;
    struct GC_stack_base sb;
    sb.mem_base = base;
    /* Caller holds the GC allocator lock so no collection can observe a
     * stack-bottom/stack-pointer mismatch during a context switch. */
    GC_set_stackbottom(NULL, &sb);
}

static size_t stack_slot_round(size_t want) {
    size_t size = 1024;
    while (size < want && size < (size_t)PROCESS_STACK_RESERVED_MAX_KB * 1024) size <<= 1;
    return size;
}

static int stack_arena_acquire(TashProcess *p, size_t limit) {
    size_t slot_size = stack_slot_round(limit);
    TashStackArena *arena = NULL;
    size_t index = 0;
    pthread_mutex_lock(&g_stack_lock);
    for (TashStackArena *a = g_stack_arenas; a != NULL; a = a->next) {
        if (a->slot_size != slot_size) continue;
        for (size_t i = 0; i < a->slot_count; i++) {
            if (!a->used[i]) {
                arena = a;
                index = i;
                break;
            }
        }
        if (arena != NULL) break;
    }
    if (arena == NULL) {
        size_t slots = 16 * 1024 * 1024 / slot_size;
        if (slots < 4) slots = 4;
        if (slots > 64) slots = 64;
        size_t bytes = slot_size * slots;
        char *memory = (char *)mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK | MAP_NORESERVE, -1, 0);
        if (memory == MAP_FAILED) {
            pthread_mutex_unlock(&g_stack_lock);
            return 0;
        }
        arena = (TashStackArena *)calloc(1, sizeof(TashStackArena));
        if (arena == NULL) {
            munmap(memory, bytes);
            pthread_mutex_unlock(&g_stack_lock);
            return 0;
        }
        arena->used = (unsigned char *)calloc(slots, 1);
        if (arena->used == NULL) {
            free(arena);
            munmap(memory, bytes);
            pthread_mutex_unlock(&g_stack_lock);
            return 0;
        }
        arena->slot_size = slot_size;
        arena->slot_count = slots;
        arena->memory = memory;
        arena->next = g_stack_arenas;
        g_stack_arenas = arena;
        index = 0;
    }
    arena->used[index] = 1;
    p->stack_arena = arena;
    p->stack_slot_index = index;
    p->stack_low = arena->memory + index * arena->slot_size;
    p->stack_size = arena->slot_size;
    p->stack_limit = limit;
    p->stack_peak_low = (uintptr_t)p->stack_low + p->stack_size;
    size_t headroom = limit / 16;
    if (headroom < 256) headroom = 256;
    if (headroom > 4096) headroom = 4096;
    p->stack_guard = (uintptr_t)p->stack_low + p->stack_size - limit + headroom;
    pthread_mutex_unlock(&g_stack_lock);
    return 1;
}

static void stack_arena_release(TashProcess *p) {
    if (p == NULL || p->stack_arena == NULL || p->stack_low == NULL) return;
    TashStackArena *arena = p->stack_arena;
    size_t index = p->stack_slot_index;
    void *slot = p->stack_low;
    size_t size = p->stack_size;
    p->stack_arena = NULL;
    p->stack_low = NULL;
    p->stack_peak_low = 0;
    p->stack_size = 0;
    p->stack_slot_index = 0;
    pthread_mutex_lock(&g_stack_lock);
    int released = 0;
    if (index < arena->slot_count && arena->used[index]) {
        arena->used[index] = 0;
        released = 1;
    }
    pthread_mutex_unlock(&g_stack_lock);
    if (released) {
        uintptr_t start = (uintptr_t)slot;
        uintptr_t end = start + size;
        uintptr_t page_start = (start + 4095u) & ~(uintptr_t)4095u;
        uintptr_t page_end = end & ~(uintptr_t)4095u;
        if (page_end > page_start) {
            madvise((void *)page_start, (size_t)(page_end - page_start), MADV_DONTNEED);
        }
    }
    (void)p;
}

static void process_park_stack(TashProcess *p) {
    if (p == NULL || p->stack_low == NULL || p->is_main || p->stack_save != NULL) return;
    if (p->wait_kind == WAIT_BLOCK) return;
    uintptr_t high = (uintptr_t)p->stack_low + p->stack_size;
    if ((high & 4095u) != 0) return;
    uintptr_t rsp = (uintptr_t)p->ctx.rsp;
    uintptr_t low = (uintptr_t)p->stack_low;
    if (rsp < low || rsp >= high) return;
    size_t len = (size_t)(high - rsp);
    void *buf = GC_MALLOC(len > 0 ? len : 1);
    if (buf == NULL) return;
    memcpy(buf, (void *)rsp, len);
    p->stack_save = buf;
    p->stack_save_len = len;
    uintptr_t page_low = rsp & ~(uintptr_t)4095;
    if (page_low < low) page_low = low;
    madvise((void *)page_low, (size_t)(high - page_low), MADV_DONTNEED);
}

static void process_restore_stack(TashProcess *p) {
    if (p == NULL || p->stack_save == NULL) return;
    void *rsp = p->ctx.rsp;
    memcpy(rsp, p->stack_save, p->stack_save_len);
    p->stack_save = NULL;
    p->stack_save_len = 0;
}

static void process_trampoline(void) {
    TashProcess *p = tls_process;
    /* A newly started process is entered with the GC allocator lock held
     * by the scheduler switch. Release it before running user code. */
    if (tls_scheduler != NULL) GC_alloc_unlock();
    if (p != NULL && p->start_proc != NULL) {
        tash_proc_call_void(p->start_proc);
    }
    if (tls_scheduler != NULL && p != NULL) {
        p->normal_exit = 1;
        process_suspend_to_scheduler(p);
    }
    _exit(0);
}

static TashProcess *create_process(void *proc, const char *name) {
    TashProcess *p = (TashProcess *)GC_MALLOC(sizeof(TashProcess));
    if (p == NULL) abort();
    memset(p, 0, sizeof(*p));

    long limit_kb = PROCESS_STACK_RESERVED_DEFAULT_KB;
    const char *env_limit = getenv("TASH_PROCESS_STACK_MAX_KB");
    if (env_limit != NULL) {
        long v = atol(env_limit);
        if (v >= 1 && v <= PROCESS_STACK_RESERVED_MAX_KB) limit_kb = v;
    } else {
        const char *env_kb = getenv("TASH_PROCESS_STACK_KB");
        if (env_kb != NULL) {
            long v = atol(env_kb);
            if (v >= 1 && v <= PROCESS_STACK_RESERVED_MAX_KB) limit_kb = v;
        }
    }
    size_t limit = (size_t)limit_kb * 1024;
    if (!stack_arena_acquire(p, limit)) return NULL;

    p->start_proc = proc;
    p->exc_state = tash_exc_state_new();
    p->state = PST_NEW;
    p->active = 1;
    p->reductions = PROCESS_REDUCTIONS_DEFAULT;
    if (name != NULL) p->name = strdup(name);

    void *stack_low = p->stack_low;
    void *stack_high = (char *)p->stack_low + p->stack_size;
    process_ctx_init(&p->ctx, stack_low, stack_high, process_trampoline);
    return p;
}

static void register_process_locked(TashProcess *p) {
    p->next_all = g_processes;
    g_processes = p;
    proc_map_put_locked(p);
    g_process_count++;
}

static void destroy_unregistered_process(TashProcess *p) {
    if (p == NULL) return;
    if (p->stack_low != NULL) {
        stack_arena_release(p);
    }
    p->stack_save = NULL;
    p->stack_save_len = 0;
    if (p->cleanup_fn != NULL) {
        void (*fn)(void *, int) = p->cleanup_fn;
        void *arg = p->cleanup_arg;
        p->cleanup_fn = NULL;
        p->cleanup_arg = NULL;
        TashProcess *prev_proc = tls_process;
        TashArenaChunk *prev_fast = tash_arena_fast_cur;
        tls_process = p;
        arena_fast_sync(p);
        fn(arg, 1);
        tls_process = prev_proc;
        tash_arena_fast_cur = prev_fast;
    }
    if (p->owned_blocks != NULL) {
        TashOwned *owned = p->owned_blocks;
        p->owned_blocks = NULL;
        tash_owned_free_list(owned);
    }
    if (p->arena != NULL) {
        TashArena *a = p->arena;
        p->arena = NULL;
        if (tash_arena_fast_cur != NULL && tls_process == p) tash_arena_fast_cur = NULL;
        tash_arena_free_all(a);
    }
    p->active = 0;
    p->state = PST_DEAD;
    p->start_proc = NULL;
    p->exc_state = NULL;
    p->dict = NULL;
}

static void process_ctx_init(TashContext *ctx, void *stack_low, void *stack_high, void (*entry)(void)) {
    memset(ctx, 0, sizeof(*ctx));
#if defined(__x86_64__)
    (void)stack_low;
    uintptr_t top = (uintptr_t)stack_high & ~(uintptr_t)15;
    top -= 8;
    *(uintptr_t *)top = 0;
    ctx->rsp = (void *)top;
    ctx->rip = (void *)entry;
    ctx->mxcsr = 0x1f80;
    ctx->fcw = 0x037f;
#else
    if (getcontext(&ctx->uc) != 0) abort();
    ctx->uc.uc_stack.ss_sp = stack_low;
    ctx->uc.uc_stack.ss_size = (char *)stack_high - (char *)stack_low;
    ctx->uc.uc_stack.ss_flags = 0;
    ctx->uc.uc_link = NULL;
    makecontext(&ctx->uc, entry, 0);
#endif
}

static void process_ctx_switch(TashContext *from, TashContext *to) {
#if defined(__x86_64__)
    tash_ctx_switch(from, to);
#else
    swapcontext(&from->uc, &to->uc);
#endif
}

static void process_suspend_to_scheduler(TashProcess *p) {
    if (tls_scheduler == NULL) return;
    GC_alloc_lock();
    gc_set_stack_bottom_locked(tls_scheduler->gc_stack_base);
    process_ctx_switch(&p->ctx, &tls_scheduler->ctx);
    GC_alloc_unlock();
}

static void tash_process_push_roots(void) {
    if (g_prev_push_other_roots != NULL) {
        g_prev_push_other_roots();
    }
    for (TashProcess *p = g_processes; p != NULL; p = p->next_all) {
        if (p->stack_low == NULL || p->stack_size == 0) continue;
        if (p->stack_save != NULL) continue;
        /* Scan the whole reserved stack slot. A process may be in a state
         * transition between scheduler and process stack at a GC stop, so
         * ctx.rsp can be stale; conservative scanning of the mapped arena
         * memory is always safe and never misses live roots. Parked stacks
         * use stack_save and are traced through the GC object graph. */
        GC_push_all_eager(p->stack_low, (char *)p->stack_low + p->stack_size);
    }
}

static void ensure_main_locked(void) {
    if (!g_main_initialized) {
        g_main_thread = pthread_self();
        g_main_thread_set = 1;
        memset(&g_main_process, 0, sizeof(g_main_process));
        g_main_process.pid = 1;
        g_main_process.is_main = 1;
        g_main_process.active = 1;
        g_main_process.state = PST_RUNNING;
        g_main_process.reductions = PROCESS_REDUCTIONS_DEFAULT;
        g_main_process.next_all = g_processes;
        g_processes = &g_main_process;
        proc_map_put_locked(&g_main_process);
        g_process_count = 1;
        g_main_initialized = 1;
    }
}

static void ensure_conc_runtime(void) {
    pthread_mutex_lock(&g_conc_lock);
    ensure_main_locked();
    if (!g_conc_initialized) {
        if (!g_push_roots_installed) {
            g_prev_push_other_roots = GC_get_push_other_roots();
            GC_set_push_other_roots(tash_process_push_roots);
            g_push_roots_installed = 1;
        }
        g_conc_initialized = 1;
        pthread_t th;
        if (GC_pthread_create(&th, NULL, timer_loop, NULL) == 0) {
            GC_pthread_detach(th);
            g_timer_started = 1;
        }
        long n = sysconf(_SC_NPROCESSORS_ONLN);
        if (n < 1) n = 1;
        if (n > 32) n = 32;
        const char *env = getenv("TASH_PROCESS_SCHEDULERS");
        if (env != NULL && atoi(env) > 0) n = atoi(env);
        if (n > 64) n = 64;
        g_scheduler_count = (int)n;
        const char *max_env = getenv("TASH_PROCESS_MAX");
        if (max_env != NULL) {
            long mv = atol(max_env);
            if (mv > 0) g_max_processes = (int)mv;
        }
        for (long i = 0; i < n; i++) {
            if (GC_pthread_create(&th, NULL, worker_loop, NULL) == 0) {
                GC_pthread_detach(th);
            }
        }
    }
    pthread_mutex_unlock(&g_conc_lock);
}

static void ensure_conc_init(void) {
    ensure_conc_runtime();
    pthread_mutex_lock(&g_conc_lock);
    int is_main_thread = g_main_thread_set && pthread_equal(pthread_self(), g_main_thread);
    pthread_mutex_unlock(&g_conc_lock);
    if (tls_process == NULL) {
        if (is_main_thread) {
            tls_process = &g_main_process;
            arena_fast_sync(tls_process);
        } else {
            TashProcess *root = (TashProcess *)GC_MALLOC(sizeof(TashProcess));
            if (root == NULL) abort();
            memset(root, 0, sizeof(*root));
            pthread_mutex_lock(&g_conc_lock);
            root->pid = g_next_pid++;
            root->is_main = 1;
            root->active = 1;
            root->state = PST_RUNNING;
            root->reductions = PROCESS_REDUCTIONS_DEFAULT;
            register_process_locked(root);
            pthread_mutex_unlock(&g_conc_lock);
            tls_process = root;
            arena_fast_sync(tls_process);
        }
    }
}

static void handle_process_after_switch_locked(TashProcess *p) {
    if (p == NULL) return;
    if (p->stack_overflow) {
        p->stack_overflow = 0;
        mark_process_dead_locked(p, "stack_overflow", 14, 1, 1);
    }
    if (p->fail_on_scheduler) {
        p->fail_on_scheduler = 0;
        void *reason = p->pending_fail_reason;
        p->pending_fail_reason = NULL;
        const char *rdata = str_data_safe(reason);
        int64_t rlen = str_len_safe(reason);
        mark_process_dead_locked(p, rdata, rlen, 1, 1);
    }
    if (p->normal_exit) {
        p->normal_exit = 0;
        if (p->state != PST_DEAD) {
            mark_process_dead_locked(p, "normal", 6, 0, 1);
        }
    }
    if (p->state == PST_DEAD) {
        cleanup_dead_process_locked(p);
        return;
    }
    if (p->state == PST_PARKING) {
        if (p->wait_kind == WAIT_IO) {
            if (p->wake_pending) {
                p->state = PST_RUNNABLE;
                enqueue_run_locked(p);
            } else {
                p->state = PST_WAITING;
            }
        } else if (p->wait_kind == WAIT_BLOCK) {
            if (p->wake_pending) {
                p->state = PST_RUNNABLE;
                enqueue_run_locked(p);
            } else {
                p->state = PST_WAITING;
            }
        } else if (p->wait_kind == WAIT_SLEEP) {
            if (p->wake_pending || (p->has_deadline && now_ms() >= p->deadline_ms)) {
                p->state = PST_RUNNABLE;
                enqueue_run_locked(p);
            } else {
                p->state = PST_WAITING;
            }
        } else {
            if (p->wake_pending || p->mail_head != NULL ||
                (p->wait_kind == WAIT_RECEIVE_TIMEOUT && p->has_deadline && now_ms() >= p->deadline_ms)) {
                p->state = PST_RUNNABLE;
                enqueue_run_locked(p);
            } else {
                p->state = PST_WAITING;
            }
        }
    } else if (p->state == PST_YIELDING) {
        p->state = PST_RUNNABLE;
        enqueue_run_locked(p);
    }
}

static void ensure_block_workers_locked(void) {
    if (g_block_started) return;
    g_block_started = 1;
    long n = 4;
    const char *env = getenv("TASH_BLOCKING_WORKERS");
    if (env != NULL && atoi(env) > 0) n = atoi(env);
    if (n > 32) n = 32;
    for (long i = 0; i < n; i++) {
        pthread_t th;
        if (GC_pthread_create(&th, NULL, block_worker_loop, NULL) == 0) {
            GC_pthread_detach(th);
            g_block_workers++;
        }
    }
}

static void *block_worker_loop(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_conc_lock);
        while (g_block_head == NULL) {
            pthread_cond_wait(&g_block_cond, &g_conc_lock);
        }
        TashBlockJob *job = g_block_head;
        g_block_head = job->next;
        if (g_block_head == NULL) g_block_tail = NULL;
        pthread_mutex_unlock(&g_conc_lock);

        int64_t ret = job->fn(job->arg);

        pthread_mutex_lock(&g_conc_lock);
        job->ret = ret;
        job->done = 1;
        TashProcess *p = job->waiter;
        if (p != NULL && p->active && p->state != PST_DEAD && p->wait_kind == WAIT_BLOCK) {
            p->block_done = 1;
            p->io_result = 1;
            p->wake_pending = 1;
            if (p->state == PST_WAITING) {
                p->state = PST_RUNNABLE;
                enqueue_run_locked(p);
            }
        }
        pthread_cond_broadcast(&g_conc_cond);
        pthread_mutex_unlock(&g_conc_lock);
    }
    return NULL;
}

int64_t tash_process_blocking_call(int64_t (*fn)(void *), void *arg) {
    if (fn == NULL) return 0;
    TashProcess *p = tls_process;
    if (p == NULL || p->is_main || tls_scheduler == NULL || p->dirty) {
        return fn(arg);
    }
    ensure_conc_init();
    p = tls_process;
    if (p == NULL || p->is_main || tls_scheduler == NULL || p->dirty) return fn(arg);

    TashBlockJob *job = (TashBlockJob *)GC_MALLOC(sizeof(TashBlockJob));
    if (job == NULL) return fn(arg);
    memset(job, 0, sizeof(*job));
    job->fn = fn;
    job->arg = arg;
    job->waiter = p;

    pthread_mutex_lock(&g_conc_lock);
    ensure_block_workers_locked();
    if (g_block_workers <= 0) {
        pthread_mutex_unlock(&g_conc_lock);
        return fn(arg);
    }
    job->next = NULL;
    if (g_block_tail != NULL) {
        g_block_tail->next = job;
    } else {
        g_block_head = job;
    }
    g_block_tail = job;
    p->block_done = 0;
    p->io_result = 0;
    p->wake_pending = 0;
    p->wait_kind = WAIT_BLOCK;
    p->has_deadline = 0;
    p->state = PST_PARKING;
    pthread_cond_signal(&g_block_cond);
    pthread_mutex_unlock(&g_conc_lock);

    process_suspend_to_scheduler(p);
    check_pending_fail(p);
    p->wait_kind = WAIT_NONE;
    p->block_done = 0;
    p->io_result = 0;
    p->wake_pending = 0;
    return job->ret;
}

static void *worker_loop(void *arg) {
    int q = arg != NULL ? 1 : 0;
    TashScheduler sched;
    memset(&sched, 0, sizeof(sched));
    struct GC_stack_base base;
    if (GC_get_stack_base(&base) == GC_SUCCESS) {
        sched.gc_stack_base = base.mem_base;
    }
    tls_scheduler = &sched;
    for (;;) {
        pthread_mutex_lock(&g_conc_lock);
        while (g_run_head[q] == NULL) {
            pthread_cond_wait(q ? &g_dirty_cond : &g_sched_cond, &g_conc_lock);
        }
        TashProcess *p = dequeue_run_locked(q);
        if (p == NULL) {
            pthread_mutex_unlock(&g_conc_lock);
            continue;
        }
        if (p->state == PST_DEAD) {
            cleanup_dead_process_locked(p);
            pthread_cond_broadcast(&g_conc_cond);
            pthread_mutex_unlock(&g_conc_lock);
            continue;
        }
        process_restore_stack(p);
        p->state = PST_RUNNING;
        pthread_mutex_unlock(&g_conc_lock);

        tls_process = p;
        arena_fast_sync(p);
        tash_tick_reductions = &p->reductions;
        tash_tick_stack_guard = p->stack_guard;
        tash_tick_peak = &p->stack_peak_low;
        tash_tick_pending_fail = &p->pending_fail;
        tash_exc_state_set(p->exc_state);
        void *stack_top = (char *)p->stack_low + p->stack_size;
        GC_alloc_lock();
        gc_set_stack_bottom_locked(stack_top);
        process_ctx_switch(&sched.ctx, &p->ctx);
        GC_alloc_unlock();
        tash_exc_state_set(NULL);
        tash_tick_reductions = NULL;
        tash_tick_stack_guard = 0;
        tash_tick_peak = NULL;
        tash_tick_pending_fail = NULL;
        tls_process = NULL;
        tash_arena_fast_cur = NULL;

        pthread_mutex_lock(&g_conc_lock);
        if (p->state == PST_PARKING) {
            process_park_stack(p);
        }
        handle_process_after_switch_locked(p);
        pthread_cond_broadcast(&g_conc_cond);
        pthread_mutex_unlock(&g_conc_lock);
    }
    return NULL;
}

static void ensure_io_poller_locked(void) {
    if (g_io_started) return;
    if (pipe2(g_io_wake, O_CLOEXEC | O_NONBLOCK) != 0) return;
    if (GC_pthread_create(&g_io_thread, NULL, io_poller_loop, NULL) == 0) {
        GC_pthread_detach(g_io_thread);
        g_io_started = 1;
    } else {
        close(g_io_wake[0]);
        close(g_io_wake[1]);
        g_io_wake[0] = -1;
        g_io_wake[1] = -1;
    }
}

static int io_waiter_linked_locked(TashIoWaiter *target) {
    TashIoWaiter *w = g_io_waiters;
    while (w != NULL) {
        if (w == target) return 1;
        w = w->next;
    }
    return 0;
}

static void io_remove_waiter_locked(TashIoWaiter *target) {
    TashIoWaiter **pp = &g_io_waiters;
    while (*pp != NULL) {
        if (*pp == target) {
            *pp = target->next;
            target->next = NULL;
            return;
        }
        pp = &(*pp)->next;
    }
}

static void io_wake_target_locked(TashIoWaiter *w, int result) {
    TashProcess *p = find_process_locked(w->target_pid);
    if (p == NULL || !p->active || p->state == PST_DEAD) return;
    p->io_result = result;
    p->wake_pending = 1;
    if (p->state == PST_WAITING) {
        p->state = PST_RUNNABLE;
        enqueue_run_locked(p);
    }
    pthread_cond_broadcast(&g_conc_cond);
}

/* Poller thread: parks socket waiters in the process runtime rather than
 * blocking scheduler workers inside poll(). */
static void *io_poller_loop(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_conc_lock);
        while (g_io_waiters == NULL) {
            pthread_cond_wait(&g_io_cond, &g_conc_lock);
        }
        size_t n = 0;
        for (TashIoWaiter *w = g_io_waiters; w != NULL; w = w->next) n++;
        struct pollfd *pfds = (struct pollfd *)calloc(n + 1, sizeof(struct pollfd));
        TashIoWaiter **waiters = (TashIoWaiter **)calloc(n, sizeof(TashIoWaiter *));
        if (pfds == NULL || waiters == NULL) {
            free(pfds);
            free(waiters);
            pthread_mutex_unlock(&g_conc_lock);
            struct timespec pause = { 0, 100000000L };
            nanosleep(&pause, NULL);
            continue;
        }
        int64_t nearest = 0;
        int has_deadline = 0;
        size_t idx = 0;
        for (TashIoWaiter *w = g_io_waiters; w != NULL; w = w->next) {
            waiters[idx] = w;
            pfds[idx].fd = w->fd;
            pfds[idx].events = w->events;
            pfds[idx].revents = 0;
            if (w->has_deadline && (!has_deadline || w->deadline_ms < nearest)) {
                nearest = w->deadline_ms;
                has_deadline = 1;
            }
            idx++;
        }
        pfds[n].fd = g_io_wake[0];
        pfds[n].events = POLLIN;
        pfds[n].revents = 0;
        int timeout = -1;
        if (has_deadline) {
            int64_t wait = nearest - now_ms();
            if (wait < 0) wait = 0;
            timeout = wait > INT_MAX ? INT_MAX : (int)wait;
        }
        pthread_mutex_unlock(&g_conc_lock);
        int pr = poll(pfds, (nfds_t)(n + 1), timeout);
        int poll_errno = errno;
        pthread_mutex_lock(&g_conc_lock);
        if (g_io_wake[0] >= 0) {
            char drain[64];
            while (read(g_io_wake[0], drain, sizeof(drain)) > 0) {}
        }
        int64_t now = now_ms();
        for (size_t i = 0; i < n; i++) {
            TashIoWaiter *w = waiters[i];
            if (!io_waiter_linked_locked(w)) continue;
            int result = -1;
            if (pr >= 0) {
                if (pfds[i].revents != 0) {
                    result = 1;
                } else if (w->has_deadline && now >= w->deadline_ms) {
                    result = 0;
                }
            } else if (poll_errno != EINTR) {
                result = -1;
            }
            if (result != -1 || (pr >= 0 && w->has_deadline && now >= w->deadline_ms)) {
                io_remove_waiter_locked(w);
                io_wake_target_locked(w, result);
            }
        }
        free(pfds);
        free(waiters);
        pthread_mutex_unlock(&g_conc_lock);
    }
    return NULL;
}

/* Timer thread wakes sleeping/timed-receive processes and delivers send_after timers. */
static void *timer_loop(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_conc_lock);
        int64_t now = now_ms();
        int64_t nearest = 0;
        int has_deadline = 0;
        TashProcess *p = g_processes;
        while (p != NULL) {
            if (p->active && p->state != PST_DEAD && p->has_deadline && p->wait_kind != WAIT_IO) {
                if (p->state == PST_WAITING || p->state == PST_PARKING) {
                    if (!has_deadline || p->deadline_ms < nearest) {
                        nearest = p->deadline_ms;
                        has_deadline = 1;
                    }
                }
            }
            p = p->next_all;
        }
        TashTimer *t = g_timers;
        while (t != NULL) {
            if (!has_deadline || t->deadline_ms < nearest) {
                nearest = t->deadline_ms;
                has_deadline = 1;
            }
            t = t->next;
        }
        if (has_deadline) {
            int64_t wait = nearest - now;
            if (wait <= 0) {
                p = g_processes;
                while (p != NULL) {
                    if (p->active && p->state != PST_DEAD && p->has_deadline &&
                        p->deadline_ms <= now) {
                        p->has_deadline = 0;
                        if (p->state == PST_WAITING) {
                            p->state = PST_RUNNABLE;
                            enqueue_run_locked(p);
                        } else if (p->state == PST_PARKING) {
                            p->wake_pending = 1;
                        }
                    }
                    p = p->next_all;
                }
                TashTimer **pp = &g_timers;
                while (*pp != NULL) {
                    TashTimer *cur = *pp;
                    if (cur->deadline_ms <= now) {
                        *pp = cur->next;
                        cur->next = NULL;
                        TashProcess *target = find_process_locked(cur->target_pid);
                        if (target != NULL && target->active && target->state != PST_DEAD) {
                            (void)enqueue_message_locked(target, cur->message);
                        }
                    } else {
                        pp = &cur->next;
                    }
                }
                pthread_cond_broadcast(&g_conc_cond);
                pthread_mutex_unlock(&g_conc_lock);
                continue;
            }
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += wait / 1000;
            ts.tv_nsec += (wait % 1000) * 1000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec += 1;
                ts.tv_nsec -= 1000000000L;
            }
            pthread_cond_timedwait(&g_timer_cond, &g_conc_lock, &ts);
        } else {
            pthread_cond_wait(&g_timer_cond, &g_conc_lock);
        }
        pthread_mutex_unlock(&g_conc_lock);
    }
    return NULL;
}

static void ensure_dirty_workers_locked(void) {
    if (g_dirty_started) return;
    g_dirty_started = 1;
    long n = 4;
    const char *env = getenv("TASH_DIRTY_SCHEDULERS");
    if (env != NULL && atoi(env) > 0) n = atoi(env);
    if (n > 32) n = 32;
    for (long i = 0; i < n; i++) {
        pthread_t th;
        if (GC_pthread_create(&th, NULL, worker_loop, (void *)1) == 0) {
            GC_pthread_detach(th);
        }
    }
}

int64_t tash_process_spawn_dirty_raw(void *proc) {
    ensure_conc_init();
    TashProcess *p = create_process(proc, NULL);
    if (p == NULL) return 0;
    p->dirty = 1;
    pthread_mutex_lock(&g_conc_lock);
    ensure_dirty_workers_locked();
    if (g_max_processes > 0 && g_process_count >= g_max_processes) {
        pthread_mutex_unlock(&g_conc_lock);
        destroy_unregistered_process(p);
        return 0;
    }
    p->pid = g_next_pid++;
    register_process_locked(p);
    p->state = PST_RUNNABLE;
    enqueue_run_locked(p);
    pthread_mutex_unlock(&g_conc_lock);
    return p->pid;
}

int64_t tash_process_spawn_dirty_named_raw(void *name, void *proc) {
    ensure_conc_init();
    const char *cname = str_data_safe(name);
    TashProcess *p = create_process(proc, cname);
    if (p == NULL) return 0;
    p->dirty = 1;
    pthread_mutex_lock(&g_conc_lock);
    ensure_dirty_workers_locked();
    TashProcess *existing = find_name_locked(cname);
    if (existing != NULL && existing != p && existing->active && existing->state != PST_DEAD) {
        pthread_mutex_unlock(&g_conc_lock);
        destroy_unregistered_process(p);
        return 0;
    }
    if (g_max_processes > 0 && g_process_count >= g_max_processes) {
        pthread_mutex_unlock(&g_conc_lock);
        destroy_unregistered_process(p);
        return 0;
    }
    p->pid = g_next_pid++;
    register_process_locked(p);
    p->state = PST_RUNNABLE;
    enqueue_run_locked(p);
    pthread_mutex_unlock(&g_conc_lock);
    return p->pid;
}

static TashFunEntry *fun_find_locked(const char *name, int64_t name_len) {
    TashFunEntry *e = g_fun_registry;
    while (e != NULL) {
        if (e->name_len == name_len && (name_len == 0 || memcmp(e->name, name, (size_t)name_len) == 0)) {
            return e;
        }
        e = e->next;
    }
    return NULL;
}

int8_t tash_process_register_factory_raw(void *name, void *proc) {
    ensure_conc_init();
    if (name == NULL || proc == NULL) return 0;
    const char *n = str_data_safe(name);
    int64_t nl = str_len_safe(name);
    pthread_mutex_lock(&g_conc_lock);
    TashFunEntry *e = fun_find_locked(n, nl);
    if (e != NULL) {
        e->proc = proc;
        pthread_mutex_unlock(&g_conc_lock);
        return 1;
    }
    e = (TashFunEntry *)GC_MALLOC(sizeof(TashFunEntry));
    if (e == NULL) {
        pthread_mutex_unlock(&g_conc_lock);
        return 0;
    }
    e->name = (char *)GC_MALLOC((size_t)nl + 1);
    if (e->name == NULL) {
        pthread_mutex_unlock(&g_conc_lock);
        return 0;
    }
    if (nl > 0) memcpy(e->name, n, (size_t)nl);
    e->name[nl] = '\0';
    e->name_len = nl;
    e->proc = proc;
    e->next = g_fun_registry;
    g_fun_registry = e;
    pthread_mutex_unlock(&g_conc_lock);
    return 1;
}

int8_t tash_process_unregister_factory_raw(void *name) {
    ensure_conc_init();
    if (name == NULL) return 0;
    const char *n = str_data_safe(name);
    int64_t nl = str_len_safe(name);
    pthread_mutex_lock(&g_conc_lock);
    int removed = 0;
    TashFunEntry **pp = &g_fun_registry;
    while (*pp != NULL) {
        TashFunEntry *e = *pp;
        if (e->name_len == nl && (nl == 0 || memcmp(e->name, n, (size_t)nl) == 0)) {
            *pp = e->next;
            e->next = NULL;
            removed = 1;
        } else {
            pp = &e->next;
        }
    }
    pthread_mutex_unlock(&g_conc_lock);
    return removed ? 1 : 0;
}

int64_t tash_process_spawn_factory_raw(void *name) {
    ensure_conc_init();
    if (name == NULL) return 0;
    const char *n = str_data_safe(name);
    int64_t nl = str_len_safe(name);
    pthread_mutex_lock(&g_conc_lock);
    TashFunEntry *e = fun_find_locked(n, nl);
    void *proc = e != NULL ? e->proc : NULL;
    pthread_mutex_unlock(&g_conc_lock);
    if (proc == NULL) return 0;
    return tash_process_spawn_raw(proc);
}

int64_t tash_process_spawn_raw(void *proc) {
    ensure_conc_init();
    TashProcess *p = create_process(proc, NULL);
    if (p == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    if (g_max_processes > 0 && g_process_count >= g_max_processes) {
        pthread_mutex_unlock(&g_conc_lock);
        destroy_unregistered_process(p);
        return 0;
    }
    p->pid = g_next_pid++;
    register_process_locked(p);
    p->state = PST_RUNNABLE;
    enqueue_run_locked(p);
    pthread_mutex_unlock(&g_conc_lock);
    return p->pid;
}

int64_t tash_process_spawn_named_raw(void *name, void *proc) {
    ensure_conc_init();
    const char *cname = str_data_safe(name);
    TashProcess *p = create_process(proc, cname);
    if (p == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *existing = find_name_locked(cname);
    if (existing != NULL && existing != p && existing->active && existing->state != PST_DEAD) {
        pthread_mutex_unlock(&g_conc_lock);
        destroy_unregistered_process(p);
        return 0;
    }
    if (g_max_processes > 0 && g_process_count >= g_max_processes) {
        pthread_mutex_unlock(&g_conc_lock);
        destroy_unregistered_process(p);
        return 0;
    }
    p->pid = g_next_pid++;
    register_process_locked(p);
    p->state = PST_RUNNABLE;
    enqueue_run_locked(p);
    pthread_mutex_unlock(&g_conc_lock);
    return p->pid;
}

int64_t tash_process_spawn_link_raw(void *proc) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    TashProcess *p = create_process(proc, NULL);
    if (p == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    if (g_max_processes > 0 && g_process_count >= g_max_processes) {
        pthread_mutex_unlock(&g_conc_lock);
        destroy_unregistered_process(p);
        return 0;
    }
    p->pid = g_next_pid++;
    register_process_locked(p);
    if (self != NULL) (void)links_add_locked(self->pid, p->pid);
    p->state = PST_RUNNABLE;
    enqueue_run_locked(p);
    pthread_mutex_unlock(&g_conc_lock);
    return p->pid;
}

int64_t tash_process_self(void) {
    ensure_conc_init();
    return tls_process != NULL ? tls_process->pid : 1;
}

int8_t tash_process_send_raw(int64_t pid, void *message) {
    ensure_conc_init();
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *target = find_process_locked(pid);
    int ok = enqueue_message_locked(target, message);
    pthread_mutex_unlock(&g_conc_lock);
    return ok ? 1 : 0;
}

int8_t tash_process_send_named_raw(void *name, void *message) {
    ensure_conc_init();
    const char *cname = str_data_safe(name);
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *target = find_name_locked(cname);
    int ok = enqueue_message_locked(target, message);
    pthread_mutex_unlock(&g_conc_lock);
    return ok ? 1 : 0;
}

int8_t tash_process_send_term_raw(int64_t pid, int64_t term) {
    ensure_conc_init();
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *target = find_process_locked(pid);
    int ok = enqueue_term_message_locked(target, term);
    pthread_mutex_unlock(&g_conc_lock);
    return ok ? 1 : 0;
}

int8_t tash_process_send_named_term_raw(void *name, int64_t term) {
    ensure_conc_init();
    const char *cname = str_data_safe(name);
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *target = find_name_locked(cname);
    int ok = enqueue_term_message_locked(target, term);
    pthread_mutex_unlock(&g_conc_lock);
    return ok ? 1 : 0;
}

static void check_pending_fail(TashProcess *p) {
    if (p == NULL || !p->pending_fail) return;
    void *reason = p->pending_fail_reason;
    p->pending_fail = 0;
    tash_process_fail_current(reason);
}

static void *main_receive_kind(TashProcess *p, int kind, int64_t timeout_ms, int *timed_out) {
    int64_t deadline = timeout_ms > 0 ? now_ms() + timeout_ms : 0;
    for (;;) {
        check_pending_fail(p);
        pthread_mutex_lock(&g_conc_lock);
        void *msg = mailbox_pop_kind_locked(p, kind);
        if (msg != NULL) {
            pthread_mutex_unlock(&g_conc_lock);
            return msg;
        }
        if (deadline != 0) {
            int64_t now = now_ms();
            if (now >= deadline) {
                pthread_mutex_unlock(&g_conc_lock);
                if (timed_out != NULL) *timed_out = 1;
                return NULL;
            }
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            int64_t wait = deadline - now;
            ts.tv_sec += wait / 1000;
            ts.tv_nsec += (wait % 1000) * 1000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec += 1;
                ts.tv_nsec -= 1000000000L;
            }
            p->state = PST_WAITING;
            pthread_cond_timedwait(&g_conc_cond, &g_conc_lock, &ts);
            p->state = PST_RUNNING;
        } else {
            p->state = PST_WAITING;
            pthread_cond_wait(&g_conc_cond, &g_conc_lock);
            p->state = PST_RUNNING;
        }
        pthread_mutex_unlock(&g_conc_lock);
    }
    return NULL;
}

static void *main_receive(TashProcess *p, int64_t timeout_ms, int *timed_out) {
    return main_receive_kind(p, MSG_KIND_STRING, timeout_ms, timed_out);
}

void *tash_process_receive_raw(void) {
    ensure_conc_init();
    check_pending_fail(tls_process);
    if (tls_process == NULL || tls_process->is_main) {
        TashProcess *mp = tls_process != NULL ? tls_process : &g_main_process;
        return main_receive(mp, 0, NULL);
    }
    TashProcess *p = tls_process;
    for (;;) {
        pthread_mutex_lock(&g_conc_lock);
        void *msg = mailbox_pop_kind_locked(p, MSG_KIND_STRING);
        if (msg != NULL) {
            pthread_mutex_unlock(&g_conc_lock);
            return msg;
        }
        p->state = PST_PARKING;
        p->wake_pending = 0;
        p->wait_kind = WAIT_RECEIVE;
        p->has_deadline = 0;
        pthread_mutex_unlock(&g_conc_lock);
        process_suspend_to_scheduler(p);
        check_pending_fail(p);
    }
}

void *tash_process_try_receive_raw(void) {
    ensure_conc_init();
    check_pending_fail(tls_process);
    TashProcess *p = tls_process;
    void *msg = NULL;
    pthread_mutex_lock(&g_conc_lock);
    if (p != NULL) msg = mailbox_pop_kind_locked(p, MSG_KIND_STRING);
    pthread_mutex_unlock(&g_conc_lock);
    if (msg != NULL) return tash_result_new(0, (int64_t)(intptr_t)msg);
    return tash_result_new(1, 0);
}

void *tash_process_receive_timeout_raw(int64_t ms) {
    ensure_conc_init();
    check_pending_fail(tls_process);
    TashProcess *p = tls_process;
    if (p == NULL || p->is_main) {
        int timed_out = 0;
        void *msg = main_receive(p != NULL ? p : &g_main_process, ms, &timed_out);
        if (msg != NULL) return tash_result_new(0, (int64_t)(intptr_t)msg);
        return tash_result_new(1, 0);
    }
    int64_t deadline = now_ms() + (ms > 0 ? ms : 0);
    for (;;) {
        pthread_mutex_lock(&g_conc_lock);
        void *msg = mailbox_pop_kind_locked(p, MSG_KIND_STRING);
        if (msg != NULL) {
            p->has_deadline = 0;
            pthread_mutex_unlock(&g_conc_lock);
            return tash_result_new(0, (int64_t)(intptr_t)msg);
        }
        if (now_ms() >= deadline) {
            p->has_deadline = 0;
            pthread_mutex_unlock(&g_conc_lock);
            return tash_result_new(1, 0);
        }
        p->state = PST_PARKING;
        p->wake_pending = 0;
        p->wait_kind = WAIT_RECEIVE_TIMEOUT;
        p->deadline_ms = deadline;
        p->has_deadline = 1;
        pthread_cond_signal(&g_timer_cond);
        pthread_mutex_unlock(&g_conc_lock);
        process_suspend_to_scheduler(p);
        check_pending_fail(p);
    }
}

int64_t tash_process_receive_term_raw(void) {
    ensure_conc_init();
    check_pending_fail(tls_process);
    if (tls_process == NULL || tls_process->is_main) {
        TashProcess *mp = tls_process != NULL ? tls_process : &g_main_process;
        void *msg = main_receive_kind(mp, MSG_KIND_TERM, 0, NULL);
        return (int64_t)(intptr_t)msg;
    }
    TashProcess *p = tls_process;
    for (;;) {
        pthread_mutex_lock(&g_conc_lock);
        void *msg = mailbox_pop_kind_locked(p, MSG_KIND_TERM);
        if (msg != NULL) {
            pthread_mutex_unlock(&g_conc_lock);
            return (int64_t)(intptr_t)msg;
        }
        p->state = PST_PARKING;
        p->wake_pending = 0;
        p->wait_kind = WAIT_RECEIVE;
        p->has_deadline = 0;
        pthread_mutex_unlock(&g_conc_lock);
        process_suspend_to_scheduler(p);
        check_pending_fail(p);
    }
}

void *tash_process_try_receive_term_raw(void) {
    ensure_conc_init();
    check_pending_fail(tls_process);
    TashProcess *p = tls_process != NULL ? tls_process : &g_main_process;
    void *msg = NULL;
    pthread_mutex_lock(&g_conc_lock);
    msg = mailbox_pop_kind_locked(p, MSG_KIND_TERM);
    pthread_mutex_unlock(&g_conc_lock);
    if (msg != NULL) return tash_result_new(0, (int64_t)(intptr_t)msg);
    return tash_result_new(1, 0);
}

void *tash_process_receive_term_timeout_raw(int64_t ms) {
    ensure_conc_init();
    check_pending_fail(tls_process);
    TashProcess *p = tls_process;
    if (p == NULL || p->is_main) {
        int timed_out = 0;
        void *msg = main_receive_kind(p != NULL ? p : &g_main_process, MSG_KIND_TERM, ms, &timed_out);
        if (msg != NULL) return tash_result_new(0, (int64_t)(intptr_t)msg);
        return tash_result_new(1, 0);
    }
    int64_t deadline = now_ms() + (ms > 0 ? ms : 0);
    for (;;) {
        pthread_mutex_lock(&g_conc_lock);
        void *msg = mailbox_pop_kind_locked(p, MSG_KIND_TERM);
        if (msg != NULL) {
            p->has_deadline = 0;
            pthread_mutex_unlock(&g_conc_lock);
            return tash_result_new(0, (int64_t)(intptr_t)msg);
        }
        if (now_ms() >= deadline) {
            p->has_deadline = 0;
            pthread_mutex_unlock(&g_conc_lock);
            return tash_result_new(1, 0);
        }
        p->state = PST_PARKING;
        p->wake_pending = 0;
        p->wait_kind = WAIT_RECEIVE_TIMEOUT;
        p->deadline_ms = deadline;
        p->has_deadline = 1;
        pthread_cond_signal(&g_timer_cond);
        pthread_mutex_unlock(&g_conc_lock);
        process_suspend_to_scheduler(p);
        check_pending_fail(p);
    }
}

int tash_process_await_fd(int fd, int events, int timeout_ms) {
    ensure_conc_init();
    check_pending_fail(tls_process);
    TashProcess *p = tls_process;
    if (p == NULL || p->is_main || tls_scheduler == NULL) {
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = (short)events;
        pfd.revents = 0;
        for (;;) {
            int pr = poll(&pfd, 1, timeout_ms < 0 ? -1 : timeout_ms);
            if (pr < 0 && errno == EINTR) continue;
            if (pr > 0) return 1;
            if (pr == 0) return 0;
            return -1;
        }
    }
    TashIoWaiter *w = (TashIoWaiter *)GC_MALLOC(sizeof(TashIoWaiter));
    if (w == NULL) return -1;
    memset(w, 0, sizeof(*w));
    w->fd = fd;
    w->events = (short)events;
    w->target_pid = p->pid;
    w->has_deadline = timeout_ms >= 0 ? 1 : 0;
    w->deadline_ms = w->has_deadline ? now_ms() + (timeout_ms > 0 ? timeout_ms : 0) : 0;
    w->result = -1;
    pthread_mutex_lock(&g_conc_lock);
    ensure_io_poller_locked();
    if (!g_io_started) {
        pthread_mutex_unlock(&g_conc_lock);
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = (short)events;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, timeout_ms < 0 ? -1 : timeout_ms);
        return pr > 0 ? 1 : (pr == 0 ? 0 : -1);
    }
    w->next = g_io_waiters;
    g_io_waiters = w;
    char byte = 1;
    ssize_t wr = write(g_io_wake[1], &byte, 1);
    (void)wr;
    pthread_cond_signal(&g_io_cond);
    p->io_result = -1;
    p->wait_kind = WAIT_IO;
    p->wake_pending = 0;
    p->deadline_ms = w->deadline_ms;
    p->has_deadline = w->has_deadline;
    p->state = PST_PARKING;
    pthread_mutex_unlock(&g_conc_lock);
    process_suspend_to_scheduler(p);
    check_pending_fail(p);
    return p->io_result;
}

void tash_process_sleep_raw(int64_t ms) {
    ensure_conc_init();
    check_pending_fail(tls_process);
    if (ms <= 0) return;
    TashProcess *p = tls_process;
    if (p == NULL || p->is_main) {
        struct timespec ts;
        ts.tv_sec = ms / 1000;
        ts.tv_nsec = (ms % 1000) * 1000000L;
        nanosleep(&ts, NULL);
        return;
    }
    int64_t deadline = now_ms() + ms;
    for (;;) {
        pthread_mutex_lock(&g_conc_lock);
        if (now_ms() >= deadline) {
            p->has_deadline = 0;
            p->wait_kind = WAIT_NONE;
            pthread_mutex_unlock(&g_conc_lock);
            return;
        }
        p->state = PST_PARKING;
        p->wake_pending = 0;
        p->wait_kind = WAIT_SLEEP;
        p->deadline_ms = deadline;
        p->has_deadline = 1;
        pthread_cond_signal(&g_timer_cond);
        pthread_mutex_unlock(&g_conc_lock);
        process_suspend_to_scheduler(p);
        check_pending_fail(p);
    }
}

void tash_process_yield_raw(void) {
    ensure_conc_init();
    check_pending_fail(tls_process);
    TashProcess *p = tls_process;
    if (p == NULL || p->is_main) {
        sched_yield();
        return;
    }
    pthread_mutex_lock(&g_conc_lock);
    p->state = PST_YIELDING;
    p->wait_kind = WAIT_NONE;
    p->has_deadline = 0;
    pthread_mutex_unlock(&g_conc_lock);
    process_suspend_to_scheduler(p);
    check_pending_fail(p);
}

static int send_exit_signal_locked(TashProcess *target, int64_t from_pid,
                                   const char *reason, int64_t reason_len) {
    if (target == NULL || !target->active || target->state == PST_DEAD) return 0;
    int kill = reason_is_kill(reason, reason_len);
    const char *use_reason = kill ? "killed" : reason;
    int64_t use_len = kill ? 6 : reason_len;
    if (!kill && target->trap_exit) {
        char prefix[64];
        int plen = snprintf(prefix, sizeof(prefix), "EXIT:%" PRId64 ":", from_pid);
        if (plen < 0) plen = 0;
        enqueue_prefixed_message_locked(target, prefix, reason, reason_len);
        return 1;
    }
    if (!kill && reason_is_normal(reason, reason_len)) {
        return 1;
    }
    if (target->state == PST_RUNNING) {
        set_pending_fail_locked(target, use_reason, use_len);
        pthread_cond_broadcast(&g_conc_cond);
        return 1;
    }
    mark_process_dead_locked(target, use_reason, use_len, 1, 0);
    return 1;
}

int8_t tash_process_exit_raw(int64_t pid, void *reason) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    if (self == NULL) return 0;
    const char *rdata = str_data_safe(reason);
    int64_t rlen = str_len_safe(reason);
    if (pid == self->pid) {
        if (reason_is_normal(rdata, rlen)) {
            tash_process_exit_self_raw(reason);
        } else {
            tash_process_fail_current(reason);
        }
        return 1;
    }
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *target = find_process_locked(pid);
    int ok = send_exit_signal_locked(target, self->pid, rdata, rlen);
    pthread_mutex_unlock(&g_conc_lock);
    return ok ? 1 : 0;
}

void tash_process_kill_pid(int64_t pid) {
    ensure_conc_init();
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *target = find_process_locked(pid);
    if (target != NULL) (void)send_exit_signal_locked(target, 0, "kill", 4);
    pthread_mutex_unlock(&g_conc_lock);
}

void tash_process_exit_self_raw(void *reason) {
    ensure_conc_init();
    TashProcess *p = tls_process;
    const char *rdata = str_data_safe(reason);
    int64_t rlen = str_len_safe(reason);
    int failed = reason_is_normal(rdata, rlen) ? 0 : 1;
    if (p == NULL) {
        exit(failed ? 1 : 0);
    }
    if (p->is_main || tls_scheduler == NULL) {
        exit(failed ? 1 : 0);
    }
    pthread_mutex_lock(&g_conc_lock);
    mark_process_dead_locked(p, rdata, rlen, failed, 1);
    pthread_cond_broadcast(&g_conc_cond);
    pthread_mutex_unlock(&g_conc_lock);
    process_suspend_to_scheduler(p);
    _exit(failed ? 1 : 0);
}

int8_t tash_process_link_raw(int64_t pid) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    if (self == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    if (pid == self->pid) {
        pthread_mutex_unlock(&g_conc_lock);
        return 1;
    }
    TashProcess *target = find_process_locked(pid);
    if (target == NULL || !target->active || target->state == PST_DEAD) {
        pthread_mutex_unlock(&g_conc_lock);
        return 0;
    }
    int ok = links_add_locked(self->pid, pid);
    pthread_mutex_unlock(&g_conc_lock);
    return ok ? 1 : 0;
}

int8_t tash_process_unlink_raw(int64_t pid) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    if (self == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    int removed = links_remove_locked(self->pid, pid);
    pthread_mutex_unlock(&g_conc_lock);
    return removed ? 1 : 0;
}

int8_t tash_process_trap_exit_raw(int8_t enabled) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    if (self == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    int old = self->trap_exit;
    self->trap_exit = enabled ? 1 : 0;
    pthread_mutex_unlock(&g_conc_lock);
    return old ? 1 : 0;
}

int8_t tash_process_alive_raw(int64_t pid) {
    ensure_conc_init();
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *p = find_process_locked(pid);
    int alive = p != NULL && p->active && p->state != PST_DEAD;
    pthread_mutex_unlock(&g_conc_lock);
    return alive ? 1 : 0;
}

int8_t tash_process_failed_raw(int64_t pid) {
    ensure_conc_init();
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *p = find_process_locked(pid);
    int failed = p != NULL && p->failed;
    pthread_mutex_unlock(&g_conc_lock);
    return failed ? 1 : 0;
}

int8_t tash_process_monitor_raw(int64_t pid) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    if (self == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *target = find_process_locked(pid);
    if (target == NULL || !target->active || target->state == PST_DEAD) {
        char prefix[64];
        int n = snprintf(prefix, sizeof(prefix), "DOWN:%" PRId64 ":", pid);
        if (n < 0) n = 0;
        void *msg = make_prefixed_message(prefix, "noproc", 6);
        int ok = enqueue_message_locked(self, msg);
        pthread_cond_broadcast(&g_conc_cond);
        pthread_mutex_unlock(&g_conc_lock);
        return ok ? 1 : 0;
    }
    TashMonitor *m = g_monitors;
    while (m != NULL) {
        if (m->watcher_pid == self->pid && m->target_pid == pid && !m->structured) {
            pthread_mutex_unlock(&g_conc_lock);
            return 1;
        }
        m = m->next;
    }
    TashMonitor *node = (TashMonitor *)GC_MALLOC(sizeof(TashMonitor));
    if (node == NULL) {
        pthread_mutex_unlock(&g_conc_lock);
        return 0;
    }
    node->watcher_pid = self->pid;
    node->target_pid = pid;
    node->ref = 0;
    node->structured = 0;
    node->next = g_monitors;
    g_monitors = node;
    pthread_mutex_unlock(&g_conc_lock);
    return 1;
}

int64_t tash_process_monitor_ref_raw(int64_t pid) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    if (self == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    int64_t ref = g_next_monitor_ref++;
    TashProcess *target = find_process_locked(pid);
    if (target == NULL || !target->active || target->state == PST_DEAD) {
        int64_t term = term_down_map(ref, pid, "noproc", 6);
        if (term > 0) (void)enqueue_term_message_locked(self, term);
        pthread_mutex_unlock(&g_conc_lock);
        return ref;
    }
    TashMonitor *node = (TashMonitor *)GC_MALLOC(sizeof(TashMonitor));
    if (node == NULL) {
        pthread_mutex_unlock(&g_conc_lock);
        return 0;
    }
    node->watcher_pid = self->pid;
    node->target_pid = pid;
    node->ref = ref;
    node->structured = 1;
    node->next = g_monitors;
    g_monitors = node;
    pthread_mutex_unlock(&g_conc_lock);
    return ref;
}

int8_t tash_process_demonitor_ref_raw(int64_t ref) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    if (self == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    int removed = 0;
    TashMonitor **pp = &g_monitors;
    while (*pp != NULL) {
        TashMonitor *m = *pp;
        if (m->watcher_pid == self->pid && m->ref == ref) {
            *pp = m->next;
            m->next = NULL;
            removed = 1;
        } else {
            pp = &m->next;
        }
    }
    pthread_mutex_unlock(&g_conc_lock);
    return removed ? 1 : 0;
}

int8_t tash_process_demonitor_raw(int64_t pid) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    if (self == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    int removed = 0;
    TashMonitor **pp = &g_monitors;
    while (*pp != NULL) {
        TashMonitor *m = *pp;
        if (m->watcher_pid == self->pid && m->target_pid == pid && !m->structured) {
            *pp = m->next;
            m->next = NULL;
            removed = 1;
        } else {
            pp = &m->next;
        }
    }
    pthread_mutex_unlock(&g_conc_lock);
    return removed ? 1 : 0;
}

static const char *process_state_name(int state) {
    switch (state) {
        case PST_NEW: return "new";
        case PST_RUNNING: return "running";
        case PST_RUNNABLE: return "runnable";
        case PST_WAITING: return "waiting";
        case PST_PARKING: return "parking";
        case PST_YIELDING: return "yielding";
        case PST_DEAD: return "dead";
        default: return "unknown";
    }
}

static int64_t mailbox_length_locked(TashProcess *p) {
    if (p == NULL) return 0;
    int64_t count = 0;
    TashMessage *m = p->mail_head;
    while (m != NULL) {
        count++;
        m = m->next;
    }
    return count;
}

int64_t tash_process_info_raw(int64_t pid) {
    ensure_conc_init();
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *p = find_process_locked(pid);
    int alive = p != NULL && p->active && p->state != PST_DEAD;
    const char *state = p == NULL ? "unknown" : process_state_name(p->state);
    int failed = p != NULL && p->failed;
    int trap = p != NULL && p->trap_exit;
    int dirty = p != NULL && p->dirty;
    int64_t mailbox = p != NULL ? mailbox_length_locked(p) : 0;
    int64_t reductions = p != NULL ? p->reductions : 0;
    int64_t stack_bytes = 0;
    int64_t stack_reserved = p != NULL ? (int64_t)p->stack_size : 0;
    if (p != NULL && p->stack_low != NULL) {
        uintptr_t high = (uintptr_t)p->stack_low + p->stack_size;
        uintptr_t peak = p->stack_peak_low != 0 ? p->stack_peak_low : (uintptr_t)p->stack_low;
        stack_bytes = (int64_t)(high - peak);
    }
    void *name = (p != NULL && p->name != NULL) ? tash_str_new(p->name, (int64_t)strlen(p->name))
                                                : tash_str_new("", 0);
    pthread_mutex_unlock(&g_conc_lock);
    int64_t info = tash_term_map_new();
    if (info <= 0) return 0;
    (void)tash_term_map_put(info, term_atom_cstr("pid"), tash_term_pid(pid));
    (void)tash_term_map_put(info, term_atom_cstr("state"), tash_term_string(tash_str_new(state, (int64_t)strlen(state))));
    (void)tash_term_map_put(info, term_atom_cstr("alive"), term_atom_cstr(alive ? "true" : "false"));
    (void)tash_term_map_put(info, term_atom_cstr("failed"), term_atom_cstr(failed ? "true" : "false"));
    (void)tash_term_map_put(info, term_atom_cstr("trap_exit"), term_atom_cstr(trap ? "true" : "false"));
    (void)tash_term_map_put(info, term_atom_cstr("dirty"), term_atom_cstr(dirty ? "true" : "false"));
    (void)tash_term_map_put(info, term_atom_cstr("mailbox"), tash_term_int(mailbox));
    (void)tash_term_map_put(info, term_atom_cstr("reductions"), tash_term_int(reductions));
    (void)tash_term_map_put(info, term_atom_cstr("stack_bytes"), tash_term_int(stack_bytes));
    (void)tash_term_map_put(info, term_atom_cstr("stack_reserved_bytes"), tash_term_int(stack_reserved));
    (void)tash_term_map_put(info, term_atom_cstr("name"), tash_term_string(name));
    return info;
}

static void *option_string(void *s) {
    if (s == NULL) return tash_result_new(1, 0);
    return tash_result_new(0, (int64_t)(intptr_t)s);
}

static TashDictEntry *dict_find_locked(TashProcess *p, const char *key, int64_t key_len) {
    if (p == NULL) return NULL;
    TashDictEntry *e = p->dict;
    while (e != NULL) {
        if (e->key_len == key_len && (key_len == 0 || memcmp(e->key, key, (size_t)key_len) == 0)) {
            return e;
        }
        e = e->next;
    }
    return NULL;
}

void *tash_process_put_raw(void *key, void *value) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    if (self == NULL) return option_string(NULL);
    const char *kdata = str_data_safe(key);
    int64_t klen = str_len_safe(key);
    pthread_mutex_lock(&g_conc_lock);
    TashDictEntry *e = dict_find_locked(self, kdata, klen);
    void *old = NULL;
    if (e != NULL) {
        old = e->value;
        e->value = copy_string_value(value);
    } else {
        TashDictEntry *n = (TashDictEntry *)GC_MALLOC(sizeof(TashDictEntry));
        if (n != NULL) {
            n->key = (char *)GC_MALLOC((size_t)klen + 1);
            if (n->key != NULL) {
                if (klen > 0) memcpy(n->key, kdata, (size_t)klen);
                n->key[klen] = '\0';
                n->key_len = klen;
                n->value = copy_string_value(value);
                n->next = self->dict;
                self->dict = n;
            }
        }
    }
    pthread_mutex_unlock(&g_conc_lock);
    return option_string(old);
}

void *tash_process_get_raw(void *key) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    if (self == NULL) return option_string(NULL);
    const char *kdata = str_data_safe(key);
    int64_t klen = str_len_safe(key);
    pthread_mutex_lock(&g_conc_lock);
    TashDictEntry *e = dict_find_locked(self, kdata, klen);
    void *v = e != NULL ? e->value : NULL;
    pthread_mutex_unlock(&g_conc_lock);
    return option_string(v);
}

void *tash_process_erase_raw(void *key) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    if (self == NULL) return option_string(NULL);
    const char *kdata = str_data_safe(key);
    int64_t klen = str_len_safe(key);
    pthread_mutex_lock(&g_conc_lock);
    TashDictEntry **pp = self != NULL ? &self->dict : NULL;
    TashDictEntry *found = NULL;
    while (pp != NULL && *pp != NULL) {
        TashDictEntry *e = *pp;
        if (e->key_len == klen && (klen == 0 || memcmp(e->key, kdata, (size_t)klen) == 0)) {
            *pp = e->next;
            e->next = NULL;
            found = e;
            break;
        }
        pp = &e->next;
    }
    void *old = found != NULL ? found->value : NULL;
    pthread_mutex_unlock(&g_conc_lock);
    return option_string(old);
}

void tash_process_erase_all_raw(void) {
    ensure_conc_init();
    TashProcess *self = tls_process;
    if (self == NULL) return;
    pthread_mutex_lock(&g_conc_lock);
    self->dict = NULL;
    pthread_mutex_unlock(&g_conc_lock);
}

int64_t tash_process_send_after_raw(int64_t ms, int64_t pid, void *message) {
    ensure_conc_init();
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *target = find_process_locked(pid);
    if (target == NULL || !target->active || target->state == PST_DEAD) {
        pthread_mutex_unlock(&g_conc_lock);
        return 0;
    }
    TashTimer *t = (TashTimer *)GC_MALLOC(sizeof(TashTimer));
    if (t == NULL) {
        pthread_mutex_unlock(&g_conc_lock);
        return 0;
    }
    t->id = g_next_timer_id++;
    t->target_pid = pid;
    t->deadline_ms = now_ms() + (ms > 0 ? ms : 0);
    t->message = copy_string_value(message);
    t->next = g_timers;
    g_timers = t;
    int64_t id = t->id;
    pthread_cond_signal(&g_timer_cond);
    pthread_mutex_unlock(&g_conc_lock);
    return id;
}

int8_t tash_process_cancel_timer_raw(int64_t id) {
    ensure_conc_init();
    pthread_mutex_lock(&g_conc_lock);
    int removed = 0;
    TashTimer **pp = &g_timers;
    while (*pp != NULL) {
        TashTimer *t = *pp;
        if (t->id == id) {
            *pp = t->next;
            t->next = NULL;
            removed = 1;
            break;
        }
        pp = &t->next;
    }
    pthread_mutex_unlock(&g_conc_lock);
    return removed ? 1 : 0;
}

int64_t tash_process_count_raw(void) {
    ensure_conc_init();
    pthread_mutex_lock(&g_conc_lock);
    int64_t count = g_process_count;
    pthread_mutex_unlock(&g_conc_lock);
    return count;
}

void *tash_arena_alloc_raw(size_t size) {
    TashProcess *p = tls_process;
    TashArena *a = p != NULL ? p->arena : NULL;
    if (a == NULL) return NULL;
    if (size == 0) size = 1;
    size = (size + 15u) & ~(size_t)15u;
    TashArenaChunk *c = a->cur;
    if (c == NULL || c->cap - c->used < size) {
        size_t cap = TASH_ARENA_CHUNK_MIN;
        if (size > cap) cap = size;
        TashArenaChunk *nc = NULL;
        if (cap == TASH_ARENA_CHUNK_MIN) {
            pthread_mutex_lock(&g_arena_pool_lock);
            if (g_arena_pool != NULL) {
                nc = g_arena_pool;
                g_arena_pool = nc->next;
                g_arena_pool_count--;
            }
            pthread_mutex_unlock(&g_arena_pool_lock);
        }
        if (nc == NULL) {
            nc = (TashArenaChunk *)malloc(sizeof(TashArenaChunk) + cap);
            if (nc == NULL) return NULL;
        }
        nc->next = NULL;
        nc->cap = cap;
        nc->used = 0;
        if (a->count == a->cap) {
            size_t ncap = a->cap ? a->cap * 2 : 8;
            TashArenaChunk **list = (TashArenaChunk **)malloc(ncap * sizeof(*list));
            if (list == NULL) return NULL;
            if (a->count > 0 && a->list != NULL) {
                memcpy(list, a->list, a->count * sizeof(*list));
            }
            free(a->list);
            a->list = list;
            a->cap = ncap;
        }
        a->list[a->count++] = nc;
        a->cur = nc;
        c = nc;
    }
    void *out = c->data + c->used;
    c->used += size;
    tash_arena_fast_cur = c;
    return out;
}

int tash_arena_try_grow(void *ptr, size_t old_size, size_t new_size) {
    TashProcess *p = tls_process;
    TashArena *a = p != NULL ? p->arena : NULL;
    if (a == NULL || a->cur == NULL || ptr == NULL) return 0;
    TashArenaChunk *c = a->cur;
    size_t old_actual = (old_size + 15u) & ~(size_t)15u;
    size_t new_actual = (new_size + 15u) & ~(size_t)15u;
    unsigned char *end = c->data + c->used;
    if ((unsigned char *)ptr + old_actual != end) return 0;
    if (c->used - old_actual + new_actual > c->cap) return 0;
    c->used = c->used - old_actual + new_actual;
    return 1;
}

int tash_arena_active(void) {
    TashProcess *p = tls_process;
    return p != NULL && p->arena != NULL;
}

int tash_arena_owns(const void *ptr) {
    if (ptr == NULL) return 0;
    TashProcess *p = tls_process;
    TashArena *a = p != NULL ? p->arena : NULL;
    if (a == NULL) return 0;
    const unsigned char *q = (const unsigned char *)ptr;
    TashArenaChunk *cur = a->cur;
    if (cur != NULL && q >= cur->data && q < cur->data + cur->used) return 1;
    for (size_t i = 0; i < a->count; i++) {
        TashArenaChunk *c = a->list[i];
        if (c == cur) continue;
        if (q >= c->data && q < c->data + c->used) return 1;
    }
    return 0;
}

static void tash_arena_free_all(TashArena *a) {
    if (a == NULL) return;
    for (size_t i = 0; i < a->count; i++) {
        TashArenaChunk *c = a->list[i];
        if (c == NULL) continue;
        if (c->cap == TASH_ARENA_CHUNK_MIN) {
            int pooled = 0;
            pthread_mutex_lock(&g_arena_pool_lock);
            if (g_arena_pool_count < 16) {
                c->next = g_arena_pool;
                g_arena_pool = c;
                g_arena_pool_count++;
                pooled = 1;
            }
            pthread_mutex_unlock(&g_arena_pool_lock);
            if (!pooled) free(c);
        } else {
            free(c);
        }
    }
    free(a->list);
    free(a);
}

void tash_arena_free_detached(void *arena) {
    tash_arena_free_all((TashArena *)arena);
}

void *tash_process_detach_arena(void) {
    TashProcess *p = tls_process;
    if (p == NULL) return NULL;
    TashArena *a = p->arena;
    p->arena = NULL;
    arena_fast_sync(p);
    return a;
}

void tash_process_hold_gc(void *ptr) {
    if (ptr == NULL) return;
    TashProcess *p = tls_process;
    if (p == NULL || p->arena == NULL) return;
    if (p->gc_hold_count == p->gc_hold_cap) {
        int ncap = p->gc_hold_cap ? p->gc_hold_cap * 2 : 16;
        void **na = (void **)GC_MALLOC((size_t)ncap * sizeof(void *));
        if (na == NULL) return;
        if (p->gc_hold_count > 0 && p->gc_hold != NULL) {
            memcpy(na, p->gc_hold, (size_t)p->gc_hold_count * sizeof(void *));
        }
        p->gc_hold = na;
        p->gc_hold_cap = ncap;
    }
    p->gc_hold[p->gc_hold_count++] = ptr;
}

void tash_process_own(void *ptr, void (*free_fn)(void *)) {
    if (ptr == NULL || free_fn == NULL) return;
    TashOwned *node = (TashOwned *)ptr;
    node->free_fn = free_fn;
    TashProcess *p = tls_process;
    if (p != NULL) {
        node->next = p->owned_blocks;
        p->owned_blocks = node;
    } else {
        node->next = g_orphan_owned;
        g_orphan_owned = node;
    }
}

void tash_process_fail_current(void *reason) {
    TashProcess *p = tls_process;
    if (p == NULL || p->is_main || tls_scheduler == NULL) {
        exit(1);
    }
    p->pending_fail = 0;
    p->pending_fail_reason = reason;
    p->fail_on_scheduler = 1;
    process_suspend_to_scheduler(p);
    _exit(1);
}

void tash_process_tick(void) {
    tash_process_tick_slow();
}

void tash_process_tick_slow(void) {
    TashProcess *p = tls_process;
    if (p == NULL || p->is_main) return;
    if (p->pending_fail) check_pending_fail(p);
    if (p->stack_guard != 0) {
        int stack_marker = 0;
        uintptr_t current = (uintptr_t)&stack_marker;
        if (current < p->stack_guard) {
            p->stack_overflow = 1;
            if (tls_scheduler != NULL) process_suspend_to_scheduler(p);
            _exit(1);
        }
        if (current < p->stack_peak_low) p->stack_peak_low = current;
    }
    if (tls_scheduler == NULL || p->state != PST_RUNNING) return;
    p->reductions--;
    if (p->reductions > 0) return;
    p->reductions = PROCESS_REDUCTIONS_DEFAULT;
    pthread_mutex_lock(&g_conc_lock);
    p->state = PST_YIELDING;
    p->wait_kind = WAIT_NONE;
    p->has_deadline = 0;
    pthread_mutex_unlock(&g_conc_lock);
    process_suspend_to_scheduler(p);
}

static int64_t spawn_cleanup_impl(void *proc, void (*cleanup)(void *, int), void *cleanup_arg, int use_arena) {
    ensure_conc_init();
    TashProcess *p = create_process(proc, NULL);
    if (p == NULL) {
        if (cleanup != NULL) cleanup(cleanup_arg, 1);
        return 0;
    }
    p->cleanup_fn = cleanup;
    p->cleanup_arg = cleanup_arg;
    if (use_arena) {
        p->arena = (TashArena *)calloc(1, sizeof(TashArena));
        if (p->arena == NULL) {
            destroy_unregistered_process(p);
            return 0;
        }
    }
    pthread_mutex_lock(&g_conc_lock);
    if (g_max_processes > 0 && g_process_count >= g_max_processes) {
        pthread_mutex_unlock(&g_conc_lock);
        destroy_unregistered_process(p);
        return 0;
    }
    p->pid = g_next_pid++;
    register_process_locked(p);
    p->state = PST_RUNNABLE;
    enqueue_run_locked(p);
    pthread_mutex_unlock(&g_conc_lock);
    return p->pid;
}

int64_t tash_process_spawn_cleanup_raw(void *proc, void (*cleanup)(void *, int), void *cleanup_arg) {
    return spawn_cleanup_impl(proc, cleanup, cleanup_arg, 0);
}

int64_t tash_process_spawn_arena_cleanup_raw(void *proc, void (*cleanup)(void *, int), void *cleanup_arg) {
    return spawn_cleanup_impl(proc, cleanup, cleanup_arg, 1);
}

/* Run `proc` on a fresh lightweight process and wait for it to finish.
 * Used by the HTTP/stream runtime so application handlers and connection
 * callbacks cannot terminate the server with a Tash-level panic. */
int8_t tash_process_run_isolated(void *proc) {
    ensure_conc_runtime();
    TashProcess *p = create_process(proc, NULL);
    if (p == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    if (g_max_processes > 0 && g_process_count >= g_max_processes) {
        pthread_mutex_unlock(&g_conc_lock);
        destroy_unregistered_process(p);
        return 0;
    }
    p->pid = g_next_pid++;
    p->keep_for_waiter = 1;
    register_process_locked(p);
    p->state = PST_RUNNABLE;
    enqueue_run_locked(p);
    pthread_cond_broadcast(&g_conc_cond);
    while (!p->cleanup_done) {
        pthread_cond_wait(&g_conc_cond, &g_conc_lock);
    }
    int failed = p->failed;
    p->keep_for_waiter = 0;
    TashProcess **pp = &g_processes;
    while (*pp != NULL) {
        if (*pp == p) {
            *pp = p->next_all;
            p->next_all = NULL;
            break;
        }
        pp = &(*pp)->next_all;
    }
    proc_map_remove_locked(p->pid);
    pthread_mutex_unlock(&g_conc_lock);
    return failed ? 0 : 1;
}

void *tash_process_whereis_raw(void *name) {
    ensure_conc_init();
    const char *cname = str_data_safe(name);
    pthread_mutex_lock(&g_conc_lock);
    TashProcess *p = find_name_locked(cname);
    int64_t pid = p != NULL ? p->pid : 0;
    pthread_mutex_unlock(&g_conc_lock);
    if (pid != 0) return tash_result_new(0, pid);
    return tash_result_new(1, 0);
}

static void *receive_match_impl(void *predicate, int64_t timeout_ms, int kind, int term_predicate) {
    ensure_conc_init();
    check_pending_fail(tls_process);
    TashProcess *p = tls_process;
    if (p == NULL) p = &g_main_process;
    void *fn = tash_proc_fn(predicate);
    void *env = tash_proc_env(predicate);
    int has_timeout = timeout_ms >= 0;
    int64_t deadline = has_timeout ? now_ms() + (timeout_ms > 0 ? timeout_ms : 0) : 0;
    for (;;) {
        TashMessage *skipped_head = NULL;
        TashMessage *skipped_tail = NULL;
        for (;;) {
            pthread_mutex_lock(&g_conc_lock);
            TashMessage *node = mailbox_pop_node_locked(p);
            pthread_mutex_unlock(&g_conc_lock);
            if (node == NULL) break;
            int8_t ok = 0;
            if (node->kind == kind) {
                if (term_predicate) {
                    ok = ((int8_t (*)(int64_t, void *))fn)((int64_t)(intptr_t)node->value, env);
                } else {
                    ok = ((int8_t (*)(void *, void *))fn)(node->value, env);
                }
            }
            if (ok) {
                pthread_mutex_lock(&g_conc_lock);
                p->has_deadline = 0;
                p->wait_kind = WAIT_NONE;
                mailbox_prepend_list_locked(p, skipped_head, skipped_tail);
                pthread_mutex_unlock(&g_conc_lock);
                return node->value;
            }
            node->next = NULL;
            if (skipped_tail == NULL) {
                skipped_head = node;
                skipped_tail = node;
            } else {
                skipped_tail->next = node;
                skipped_tail = node;
            }
            check_pending_fail(p);
        }
        pthread_mutex_lock(&g_conc_lock);
        TashMessage *new_head = p->mail_head;
        mailbox_prepend_list_locked(p, skipped_head, skipped_tail);
        if (new_head != NULL) {
            pthread_mutex_unlock(&g_conc_lock);
            continue;
        }
        if (has_timeout && now_ms() >= deadline) {
            p->has_deadline = 0;
            p->wait_kind = WAIT_NONE;
            pthread_mutex_unlock(&g_conc_lock);
            return NULL;
        }
        if (p->is_main) {
            p->state = PST_WAITING;
            if (has_timeout) {
                int64_t wait = deadline - now_ms();
                if (wait < 0) wait = 0;
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_sec += wait / 1000;
                ts.tv_nsec += (wait % 1000) * 1000000L;
                if (ts.tv_nsec >= 1000000000L) {
                    ts.tv_sec += 1;
                    ts.tv_nsec -= 1000000000L;
                }
                pthread_cond_timedwait(&g_conc_cond, &g_conc_lock, &ts);
            } else {
                pthread_cond_wait(&g_conc_cond, &g_conc_lock);
            }
            p->state = PST_RUNNING;
            pthread_mutex_unlock(&g_conc_lock);
            check_pending_fail(p);
            continue;
        }
        p->state = PST_PARKING;
        p->wake_pending = 0;
        if (has_timeout) {
            p->wait_kind = WAIT_RECEIVE_TIMEOUT;
            p->deadline_ms = deadline;
            p->has_deadline = 1;
            pthread_cond_signal(&g_timer_cond);
        } else {
            p->wait_kind = WAIT_RECEIVE;
            p->has_deadline = 0;
        }
        pthread_mutex_unlock(&g_conc_lock);
        process_suspend_to_scheduler(p);
        check_pending_fail(p);
    }
}

void *tash_process_receive_if_timeout_raw(void *predicate, int64_t timeout_ms) {
    void *found = receive_match_impl(predicate, timeout_ms, MSG_KIND_STRING, 0);
    if (found != NULL) return tash_result_new(0, (int64_t)(intptr_t)found);
    return tash_result_new(1, 0);
}

void *tash_process_receive_if_raw(void *predicate) {
    return receive_match_impl(predicate, -1, MSG_KIND_STRING, 0);
}

int64_t tash_process_receive_term_if_raw(void *predicate) {
    void *found = receive_match_impl(predicate, -1, MSG_KIND_TERM, 1);
    return (int64_t)(intptr_t)found;
}

void *tash_process_receive_term_if_timeout_raw(void *predicate, int64_t timeout_ms) {
    void *found = receive_match_impl(predicate, timeout_ms, MSG_KIND_TERM, 1);
    if (found != NULL) return tash_result_new(0, (int64_t)(intptr_t)found);
    return tash_result_new(1, 0);
}


/* ================================================================== */
/* ETS-style in-memory term tables                                    */
/* ================================================================== */

#define ETS_KIND_SET 0
#define ETS_KIND_BAG 1
#define ETS_KIND_DUPLICATE_BAG 2

typedef struct EtsEntry {
    int64_t key;
    int64_t value;
    struct EtsEntry *next;
} EtsEntry;

typedef struct EtsTable {
    int64_t id;
    int active;
    int kind;
    int64_t owner_pid;
    char *name;
    EtsEntry *head;
    EtsEntry *tail;
    int64_t count;
    struct EtsTable *next;
} EtsTable;

static pthread_mutex_t g_ets_lock = PTHREAD_MUTEX_INITIALIZER;
static EtsTable *g_ets_tables = NULL;
static int64_t g_next_ets_id = 1;

static EtsTable *ets_find_locked(int64_t id) {
    if (id <= 0) return NULL;
    EtsTable *t = g_ets_tables;
    while (t != NULL) {
        if (t->id == id && t->active) return t;
        t = t->next;
    }
    return NULL;
}

static EtsTable *ets_find_name_locked(const char *name, int64_t len) {
    if (name == NULL || len <= 0) return NULL;
    EtsTable *t = g_ets_tables;
    while (t != NULL) {
        if (t->active && (int64_t)strlen(t->name) == len && memcmp(t->name, name, (size_t)len) == 0) return t;
        t = t->next;
    }
    return NULL;
}

static int ets_kind_from_string(const char *kind, int64_t len) {
    if (len == 3 && memcmp(kind, "bag", 3) == 0) return ETS_KIND_BAG;
    if (len == 13 && memcmp(kind, "duplicate_bag", 13) == 0) return ETS_KIND_DUPLICATE_BAG;
    return ETS_KIND_SET;
}

static const char *ets_kind_name(int kind) {
    if (kind == ETS_KIND_BAG) return "bag";
    if (kind == ETS_KIND_DUPLICATE_BAG) return "duplicate_bag";
    return "set";
}

static int64_t ets_uint_key(int64_t term) {
    if (term == 0) return 0;
    if (!tash_term_is_tuple(term)) return 0;
    if (tash_term_tuple_len(term) < 1) return 0;
    return tash_term_tuple_get(term, 0);
}

static void ets_clear_entries_locked(EtsTable *t) {
    t->head = NULL;
    t->tail = NULL;
    t->count = 0;
}

static void ets_append_locked(EtsTable *t, int64_t value) {
    EtsEntry *e = (EtsEntry *)GC_MALLOC(sizeof(EtsEntry));
    if (e == NULL) return;
    e->value = value;
    e->key = tash_term_tuple_get(value, 0);
    e->next = NULL;
    if (t->tail != NULL) t->tail->next = e;
    else t->head = e;
    t->tail = e;
    t->count++;
}

int64_t tash_ets_create(void *name, void *kind) {
    const char *n = str_data_safe(name);
    int64_t nlen = str_len_safe(name);
    const char *k = str_data_safe(kind);
    int64_t klen = str_len_safe(kind);
    pthread_mutex_lock(&g_ets_lock);
    if (nlen > 0) {
        EtsTable *existing = ets_find_name_locked(n, nlen);
        if (existing != NULL) {
            int64_t id = existing->id;
            pthread_mutex_unlock(&g_ets_lock);
            return id;
        }
    }
    EtsTable *t = (EtsTable *)GC_MALLOC(sizeof(EtsTable));
    if (t == NULL) {
        pthread_mutex_unlock(&g_ets_lock);
        return 0;
    }
    memset(t, 0, sizeof(*t));
    t->id = g_next_ets_id++;
    t->active = 1;
    t->kind = ets_kind_from_string(k, klen);
    t->owner_pid = tls_process != NULL ? tls_process->pid : 1;
    t->name = (char *)GC_MALLOC((size_t)nlen + 1);
    if (t->name == NULL) {
        pthread_mutex_unlock(&g_ets_lock);
        return 0;
    }
    if (nlen > 0) memcpy(t->name, n, (size_t)nlen);
    t->name[nlen] = '\0';
    t->next = g_ets_tables;
    g_ets_tables = t;
    int64_t id = t->id;
    pthread_mutex_unlock(&g_ets_lock);
    return id;
}

int64_t tash_ets_find(void *name) {
    const char *n = str_data_safe(name);
    int64_t nlen = str_len_safe(name);
    pthread_mutex_lock(&g_ets_lock);
    EtsTable *t = ets_find_name_locked(n, nlen);
    int64_t id = t != NULL ? t->id : 0;
    pthread_mutex_unlock(&g_ets_lock);
    return id;
}

int8_t tash_ets_delete(int64_t id) {
    pthread_mutex_lock(&g_ets_lock);
    EtsTable **pp = &g_ets_tables;
    while (*pp != NULL) {
        EtsTable *t = *pp;
        if (t->id == id && t->active) {
            *pp = t->next;
            t->active = 0;
            t->next = NULL;
            ets_clear_entries_locked(t);
            pthread_mutex_unlock(&g_ets_lock);
            return 1;
        }
        pp = &t->next;
    }
    pthread_mutex_unlock(&g_ets_lock);
    return 0;
}

void *tash_ets_name(int64_t id) {
    pthread_mutex_lock(&g_ets_lock);
    EtsTable *t = ets_find_locked(id);
    void *out = tash_str_new(t != NULL ? t->name : "", t != NULL ? (int64_t)strlen(t->name) : 0);
    pthread_mutex_unlock(&g_ets_lock);
    return out;
}

void *tash_ets_kind(int64_t id) {
    pthread_mutex_lock(&g_ets_lock);
    EtsTable *t = ets_find_locked(id);
    const char *k = t != NULL ? ets_kind_name(t->kind) : "deleted";
    void *out = tash_str_new(k, (int64_t)strlen(k));
    pthread_mutex_unlock(&g_ets_lock);
    return out;
}

int8_t tash_ets_insert(int64_t id, int64_t term) {
    int64_t key = ets_uint_key(term);
    if (key == 0) return 0;
    int64_t cloned = (int64_t)(intptr_t)tash_term_clone((void *)(intptr_t)term);
    if (cloned == 0) return 0;
    pthread_mutex_lock(&g_ets_lock);
    EtsTable *t = ets_find_locked(id);
    if (t == NULL) {
        pthread_mutex_unlock(&g_ets_lock);
        return 0;
    }
    if (t->kind == ETS_KIND_SET) {
        EtsEntry **pp = &t->head;
        EtsEntry *prev = NULL;
        while (*pp != NULL) {
            EtsEntry *e = *pp;
            if (tash_term_equal(key, e->key)) {
                *pp = e->next;
                t->count--;
                if (t->tail == e) t->tail = prev;
            } else {
                prev = e;
                pp = &e->next;
            }
        }
        ets_append_locked(t, cloned);
    } else if (t->kind == ETS_KIND_BAG) {
        EtsEntry *e = t->head;
        while (e != NULL) {
            if (tash_term_equal(key, e->key) && tash_term_equal(cloned, e->value)) {
                pthread_mutex_unlock(&g_ets_lock);
                return 1;
            }
            e = e->next;
        }
        ets_append_locked(t, cloned);
    } else {
        ets_append_locked(t, cloned);
    }
    pthread_mutex_unlock(&g_ets_lock);
    return 1;
}

int64_t tash_ets_lookup_count(int64_t id, int64_t key) {
    pthread_mutex_lock(&g_ets_lock);
    EtsTable *t = ets_find_locked(id);
    int64_t n = 0;
    if (t != NULL && key != 0) {
        EtsEntry *e = t->head;
        while (e != NULL) {
            if (tash_term_equal(key, e->key)) n++;
            e = e->next;
        }
    }
    pthread_mutex_unlock(&g_ets_lock);
    return n;
}

int64_t tash_ets_lookup_at(int64_t id, int64_t key, int64_t index) {
    pthread_mutex_lock(&g_ets_lock);
    EtsTable *t = ets_find_locked(id);
    int64_t out = 0;
    if (t != NULL && key != 0 && index >= 0) {
        EtsEntry *e = t->head;
        int64_t i = 0;
        while (e != NULL) {
            if (tash_term_equal(key, e->key)) {
                if (i == index) {
                    out = (int64_t)(intptr_t)tash_term_clone((void *)(intptr_t)e->value);
                    break;
                }
                i++;
            }
            e = e->next;
        }
    }
    pthread_mutex_unlock(&g_ets_lock);
    return out;
}

int64_t tash_ets_get(int64_t id, int64_t key) {
    return tash_ets_lookup_at(id, key, 0);
}

int8_t tash_ets_member(int64_t id, int64_t key) {
    return tash_ets_lookup_count(id, key) > 0 ? 1 : 0;
}

int64_t tash_ets_count(int64_t id) {
    pthread_mutex_lock(&g_ets_lock);
    EtsTable *t = ets_find_locked(id);
    int64_t n = t != NULL ? t->count : 0;
    pthread_mutex_unlock(&g_ets_lock);
    return n;
}

int64_t tash_ets_delete_key(int64_t id, int64_t key) {
    pthread_mutex_lock(&g_ets_lock);
    EtsTable *t = ets_find_locked(id);
    int64_t removed = 0;
    if (t != NULL && key != 0) {
        EtsEntry **pp = &t->head;
        EtsEntry *prev = NULL;
        while (*pp != NULL) {
            EtsEntry *e = *pp;
            if (tash_term_equal(key, e->key)) {
                *pp = e->next;
                removed++;
                t->count--;
                if (t->tail == e) t->tail = prev;
            } else {
                prev = e;
                pp = &e->next;
            }
        }
    }
    pthread_mutex_unlock(&g_ets_lock);
    return removed;
}

int8_t tash_ets_delete_term(int64_t id, int64_t term) {
    if (term == 0) return 0;
    pthread_mutex_lock(&g_ets_lock);
    EtsTable *t = ets_find_locked(id);
    int removed = 0;
    if (t != NULL) {
        EtsEntry **pp = &t->head;
        EtsEntry *prev = NULL;
        while (*pp != NULL) {
            EtsEntry *e = *pp;
            if (tash_term_equal(term, e->value)) {
                *pp = e->next;
                removed++;
                t->count--;
                if (t->tail == e) t->tail = prev;
            } else {
                prev = e;
                pp = &e->next;
            }
        }
    }
    pthread_mutex_unlock(&g_ets_lock);
    return removed > 0 ? 1 : 0;
}

int64_t tash_ets_delete_all(int64_t id) {
    pthread_mutex_lock(&g_ets_lock);
    EtsTable *t = ets_find_locked(id);
    int64_t removed = 0;
    if (t != NULL) {
        removed = t->count;
        ets_clear_entries_locked(t);
    }
    pthread_mutex_unlock(&g_ets_lock);
    return removed;
}

int64_t tash_ets_all_count(int64_t id) {
    return tash_ets_count(id);
}

int64_t tash_ets_all_at(int64_t id, int64_t index) {
    pthread_mutex_lock(&g_ets_lock);
    EtsTable *t = ets_find_locked(id);
    int64_t out = 0;
    if (t != NULL && index >= 0 && index < t->count) {
        EtsEntry *e = t->head;
        int64_t i = 0;
        while (e != NULL && i < index) {
            e = e->next;
            i++;
        }
        if (e != NULL) out = (int64_t)(intptr_t)tash_term_clone((void *)(intptr_t)e->value);
    }
    pthread_mutex_unlock(&g_ets_lock);
    return out;
}

static void ets_cleanup_owner_locked(int64_t pid) {
    EtsTable **pp = &g_ets_tables;
    while (*pp != NULL) {
        EtsTable *t = *pp;
        if (t->owner_pid == pid) {
            *pp = t->next;
            t->active = 0;
            t->next = NULL;
            ets_clear_entries_locked(t);
        } else {
            pp = &t->next;
        }
    }
}

static void ets_cleanup_owner(int64_t pid) {
    pthread_mutex_lock(&g_ets_lock);
    ets_cleanup_owner_locked(pid);
    pthread_mutex_unlock(&g_ets_lock);
}
