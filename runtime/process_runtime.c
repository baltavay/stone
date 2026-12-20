#define _GNU_SOURCE
#ifndef GC_THREADS
#define GC_THREADS
#endif
#include "runtime.h"

#include <gc.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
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

/* A first-generation BEAM-inspired actor runtime.
 *
 * Tash processes are stackful green processes scheduled onto a pool of
 * pthread scheduler workers. Each process has its own stack and mailbox;
 * messages are copied. A process parks on receive/sleep/yield and a scheduler
 * worker switches to the next runnable process with swapcontext.
 *
 * The Boehm collector is shared and conservative. Suspended process stacks are
 * registered as GC roots, and the worker's GC stack bottom is switched while
 * executing a process stack so collections can scan the active fiber safely.
 */

#define PROCESS_STACK_DEFAULT_KB 64
#define PROCESS_STACK_MAX_KB 1024
#define PROCESS_REDUCTIONS_DEFAULT 4000

typedef struct TashMessage {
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
    WAIT_SLEEP
} TashWaitKind;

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
    void *start_proc;
    void *exc_state;
    void *exit_reason;
    int failed;
    void *stack_base;
    size_t stack_size;
    size_t stack_map_len;
    char *name;
    ucontext_t ctx;
    TashMessage *mail_head;
    TashMessage *mail_tail;
    struct TashProcess *next_all;
    struct TashProcess *next_run;
} TashProcess;

typedef struct TashScheduler {
    ucontext_t ctx;
    void *gc_stack_base;
} TashScheduler;

typedef struct TashMonitor {
    int64_t watcher_pid;
    int64_t target_pid;
    struct TashMonitor *next;
} TashMonitor;

static pthread_mutex_t g_conc_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_conc_cond = PTHREAD_COND_INITIALIZER;

static int g_conc_initialized = 0;
static int g_next_pid = 2;
static TashProcess *g_processes = NULL;
static TashProcess *g_run_head = NULL;
static TashProcess *g_run_tail = NULL;
static TashMonitor *g_monitors = NULL;
static TashProcess g_main_process;
static pthread_t g_main_thread;
static int g_main_thread_set = 0;
static int g_main_initialized = 0;
static int g_scheduler_count = 0;
static int g_timer_started = 0;

static _Thread_local TashProcess *tls_process = NULL;
static _Thread_local TashScheduler *tls_scheduler = NULL;

static void notify_monitors_locked(TashProcess *target, const char *reason, int64_t reason_len);
static int enqueue_message_locked(TashProcess *target, void *message);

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
    return tash_str_new(data, len);
}

static TashProcess *find_process_locked(int64_t pid) {
    TashProcess *p = g_processes;
    while (p != NULL) {
        if (p->pid == pid) return p;
        p = p->next_all;
    }
    return NULL;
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
    p->next_run = NULL;
    if (g_run_tail == NULL) {
        g_run_head = p;
        g_run_tail = p;
    } else {
        g_run_tail->next_run = p;
        g_run_tail = p;
    }
}

static TashProcess *dequeue_run_locked(void) {
    TashProcess *p = g_run_head;
    if (p == NULL) return NULL;
    g_run_head = p->next_run;
    if (g_run_head == NULL) g_run_tail = NULL;
    p->next_run = NULL;
    return p;
}

static void mailbox_append_locked(TashProcess *p, void *value) {
    TashMessage *m = (TashMessage *)GC_MALLOC(sizeof(TashMessage));
    if (m == NULL) abort();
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

static void *mailbox_pop_locked(TashProcess *p) {
    TashMessage *m = p->mail_head;
    if (m == NULL) return NULL;
    p->mail_head = m->next;
    if (p->mail_head == NULL) p->mail_tail = NULL;
    return m->value;
}

static TashMessage *mailbox_pop_node_locked(TashProcess *p) {
    TashMessage *m = p->mail_head;
    if (m == NULL) return NULL;
    p->mail_head = m->next;
    if (p->mail_head == NULL) p->mail_tail = NULL;
    m->next = NULL;
    return m;
}

static void mailbox_prepend_list_locked(TashProcess *p, TashMessage *head, TashMessage *tail) {
    if (head == NULL) return;
    tail->next = p->mail_head;
    p->mail_head = head;
    if (p->mail_tail == NULL) p->mail_tail = tail;
}

/* Boehm stack-bottom switch. */
typedef struct StackBaseArg {
    void *base;
} StackBaseArg;

static void *gc_set_stackbottom_cb(void *arg) {
    StackBaseArg *a = (StackBaseArg *)arg;
    struct GC_stack_base sb;
    sb.mem_base = a->base;
    GC_set_stackbottom(NULL, &sb);
    return NULL;
}

static void gc_set_stack_bottom(void *base) {
    if (base == NULL) return;
    StackBaseArg arg;
    arg.base = base;
    GC_call_with_alloc_lock(gc_set_stackbottom_cb, &arg);
}

static void process_trampoline(void) {
    TashProcess *p = tls_process;
    if (p != NULL && p->start_proc != NULL) {
        tash_proc_call_void(p->start_proc);
    }
    /* Tash runs until it returns or calls receive/sleep; bootstrap processes
     * simply exit when their closure returns. */
    pthread_mutex_lock(&g_conc_lock);
    if (p != NULL) {
        p->state = PST_DEAD;
        p->failed = 0;
        p->exit_reason = NULL;
        notify_monitors_locked(p, "normal", 6);
    }
    pthread_cond_broadcast(&g_conc_cond);
    pthread_mutex_unlock(&g_conc_lock);
    if (tls_scheduler != NULL && p != NULL) {
        swapcontext(&p->ctx, &tls_scheduler->ctx);
    }
    _exit(0);
}

static TashProcess *create_process(void *proc, const char *name) {
    TashProcess *p = (TashProcess *)GC_MALLOC(sizeof(TashProcess));
    if (p == NULL) abort();
    memset(p, 0, sizeof(*p));

    long kb = PROCESS_STACK_DEFAULT_KB;
    const char *env_kb = getenv("TASH_PROCESS_STACK_KB");
    if (env_kb != NULL) {
        long v = atol(env_kb);
        if (v >= 16 && v <= PROCESS_STACK_MAX_KB) kb = v;
    }
    size_t usable = (size_t)kb * 1024;
    size_t map_len = usable + 4096;
    void *base = mmap(NULL, map_len, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
    if (base == MAP_FAILED) return NULL;
    mprotect(base, 4096, PROT_NONE);
    void *stack_low = (char *)base + 4096;
    void *stack_high = (char *)stack_low + usable;

    p->stack_base = base;
    p->stack_size = usable;
    p->stack_map_len = map_len;
    p->start_proc = proc;
    p->exc_state = tash_exc_state_new();
    p->state = PST_NEW;
    p->active = 1;
    p->reductions = PROCESS_REDUCTIONS_DEFAULT;
    if (name != NULL) p->name = strdup(name);

    if (getcontext(&p->ctx) != 0) {
        munmap(base, map_len);
        return NULL;
    }
    p->ctx.uc_stack.ss_sp = stack_low;
    p->ctx.uc_stack.ss_size = usable;
    p->ctx.uc_stack.ss_flags = 0;
    p->ctx.uc_link = NULL;
    makecontext(&p->ctx, process_trampoline, 0);
    GC_add_roots(stack_low, stack_high);
    return p;
}

static void register_process_locked(TashProcess *p) {
    p->next_all = g_processes;
    g_processes = p;
}

static void maybe_register_name_locked(TashProcess *p, const char *name, int64_t *out_pid, int *out_ok) {
    if (name == NULL) return;
    TashProcess *existing = find_name_locked(name);
    if (existing != NULL && existing != p && existing->active && existing->state != PST_DEAD) {
        *out_ok = 0;
        return;
    }
    *out_pid = p->pid;
    *out_ok = 1;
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
        g_main_initialized = 1;
    }
}

static void *worker_loop(void *arg);
static void *timer_loop(void *arg);

static void ensure_conc_init(void) {
    pthread_mutex_lock(&g_conc_lock);
    ensure_main_locked();
    if (!g_conc_initialized) {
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
        for (long i = 0; i < n; i++) {
            if (GC_pthread_create(&th, NULL, worker_loop, NULL) == 0) {
                GC_pthread_detach(th);
            }
        }
    }
    int is_main_thread = g_main_thread_set && pthread_equal(pthread_self(), g_main_thread);
    pthread_mutex_unlock(&g_conc_lock);
    if (tls_process == NULL) {
        if (is_main_thread) {
            tls_process = &g_main_process;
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
        }
    }
}

static void handle_process_after_switch(TashProcess *p) {
    if (p->state == PST_DEAD) {
        if (p->stack_base != NULL) {
            void *stack_low = (char *)p->stack_base + 4096;
            void *stack_high = (char *)stack_low + p->stack_size;
            GC_remove_roots(stack_low, stack_high);
            munmap(p->stack_base, p->stack_map_len);
            p->stack_base = NULL;
        }
        p->active = 0;
        p->start_proc = NULL;
        p->exc_state = NULL;
        p->mail_head = NULL;
        p->mail_tail = NULL;
        if (p->name != NULL) {
            free(p->name);
            p->name = NULL;
        }
        return;
    }
    if (p->state == PST_PARKING) {
        if (p->wait_kind == WAIT_SLEEP) {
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

static void *worker_loop(void *arg) {
    (void)arg;
    TashScheduler sched;
    memset(&sched, 0, sizeof(sched));
    struct GC_stack_base base;
    if (GC_get_stack_base(&base) == GC_SUCCESS) {
        sched.gc_stack_base = base.mem_base;
    }
    tls_scheduler = &sched;
    for (;;) {
        pthread_mutex_lock(&g_conc_lock);
        while (g_run_head == NULL) {
            pthread_cond_wait(&g_conc_cond, &g_conc_lock);
        }
        TashProcess *p = dequeue_run_locked();
        if (p == NULL) {
            pthread_mutex_unlock(&g_conc_lock);
            continue;
        }
        p->state = PST_RUNNING;
        pthread_mutex_unlock(&g_conc_lock);

        tls_process = p;
        tash_exc_state_set(p->exc_state);
        void *stack_top = (char *)p->stack_base + 4096 + p->stack_size;
        gc_set_stack_bottom(stack_top);
        swapcontext(&sched.ctx, &p->ctx);
        gc_set_stack_bottom(sched.gc_stack_base);
        tash_exc_state_set(NULL);
        tls_process = NULL;

        pthread_mutex_lock(&g_conc_lock);
        handle_process_after_switch(p);
        pthread_cond_broadcast(&g_conc_cond);
        pthread_mutex_unlock(&g_conc_lock);
    }
    return NULL;
}

/* Timer thread wakes sleeping or timed-receive processes. */
static void *timer_loop(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_conc_lock);
        int64_t now = now_ms();
        int64_t nearest = 0;
        int has_deadline = 0;
        TashProcess *p = g_processes;
        while (p != NULL) {
            if (p->active && p->state != PST_DEAD && p->has_deadline) {
                if (p->state == PST_WAITING || p->state == PST_PARKING) {
                    if (!has_deadline || p->deadline_ms < nearest) {
                        nearest = p->deadline_ms;
                        has_deadline = 1;
                    }
                }
            }
            p = p->next_all;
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
            pthread_cond_timedwait(&g_conc_cond, &g_conc_lock, &ts);
        } else {
            pthread_cond_wait(&g_conc_cond, &g_conc_lock);
        }
        pthread_mutex_unlock(&g_conc_lock);
    }
    return NULL;
}

int64_t tash_process_spawn_raw(void *proc) {
    ensure_conc_init();
    TashProcess *p = create_process(proc, NULL);
    if (p == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    p->pid = g_next_pid++;
    register_process_locked(p);
    p->state = PST_RUNNABLE;
    enqueue_run_locked(p);
    pthread_cond_broadcast(&g_conc_cond);
    pthread_mutex_unlock(&g_conc_lock);
    return p->pid;
}

int64_t tash_process_spawn_named_raw(void *name, void *proc) {
    ensure_conc_init();
    const char *cname = str_data_safe(name);
    TashProcess *p = create_process(proc, cname);
    if (p == NULL) return 0;
    pthread_mutex_lock(&g_conc_lock);
    int ok = 1;
    int64_t existing_pid = 0;
    maybe_register_name_locked(p, cname, &existing_pid, &ok);
    if (!ok) {
        pthread_mutex_unlock(&g_conc_lock);
        void *stack_low = (char *)p->stack_base + 4096;
        void *stack_high = (char *)stack_low + p->stack_size;
        GC_remove_roots(stack_low, stack_high);
        munmap(p->stack_base, p->stack_map_len);
        p->stack_base = NULL;
        p->active = 0;
        p->state = PST_DEAD;
        return 0;
    }
    p->pid = g_next_pid++;
    register_process_locked(p);
    p->state = PST_RUNNABLE;
    enqueue_run_locked(p);
    pthread_cond_broadcast(&g_conc_cond);
    pthread_mutex_unlock(&g_conc_lock);
    return p->pid;
}

int64_t tash_process_self(void) {
    ensure_conc_init();
    return tls_process != NULL ? tls_process->pid : 1;
}

static int enqueue_message_locked(TashProcess *target, void *message) {
    if (target == NULL || !target->active || target->state == PST_DEAD) return 0;
    void *copy = copy_string_value(message);
    mailbox_append_locked(target, copy);
    if (target->is_main) {
        pthread_cond_broadcast(&g_conc_cond);
    } else if (target->state == PST_WAITING) {
        target->state = PST_RUNNABLE;
        enqueue_run_locked(target);
        pthread_cond_broadcast(&g_conc_cond);
    } else if (target->state == PST_PARKING) {
        target->wake_pending = 1;
        pthread_cond_broadcast(&g_conc_cond);
    } else {
        /* RUNNING or RUNNABLE will observe the mailbox on its next receive. */
        pthread_cond_broadcast(&g_conc_cond);
    }
    return 1;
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
    int64_t total = (int64_t)plen + reason_len;
    char *buf = (char *)malloc((size_t)total + 1);
    if (buf == NULL) return;
    memcpy(buf, prefix, (size_t)plen);
    memcpy(buf + plen, reason, (size_t)reason_len);
    buf[total] = '\0';
    void *message = tash_str_new(buf, total);
    free(buf);
    TashMonitor **pp = &g_monitors;
    while (*pp != NULL) {
        TashMonitor *m = *pp;
        if (m->target_pid == target->pid) {
            *pp = m->next;
            TashProcess *watcher = find_process_locked(m->watcher_pid);
            if (watcher != NULL) enqueue_message_locked(watcher, message);
            m->next = NULL;
        } else {
            pp = &m->next;
        }
    }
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

static void *main_receive(TashProcess *p, int64_t timeout_ms, int *timed_out) {
    int64_t deadline = timeout_ms > 0 ? now_ms() + timeout_ms : 0;
    pthread_mutex_lock(&g_conc_lock);
    for (;;) {
        void *msg = mailbox_pop_locked(p);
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
    }
    pthread_mutex_unlock(&g_conc_lock);
    return NULL;
}

void *tash_process_receive_raw(void) {
    ensure_conc_init();
    if (tls_process == NULL || tls_process->is_main) {
        TashProcess *mp = tls_process != NULL ? tls_process : &g_main_process;
        return main_receive(mp, 0, NULL);
    }
    TashProcess *p = tls_process;
    for (;;) {
        pthread_mutex_lock(&g_conc_lock);
        void *msg = mailbox_pop_locked(p);
        if (msg != NULL) {
            pthread_mutex_unlock(&g_conc_lock);
            return msg;
        }
        p->state = PST_PARKING;
        p->wake_pending = 0;
        p->wait_kind = WAIT_RECEIVE;
        p->has_deadline = 0;
        pthread_mutex_unlock(&g_conc_lock);
        swapcontext(&p->ctx, &tls_scheduler->ctx);
    }
}

void *tash_process_try_receive_raw(void) {
    ensure_conc_init();
    TashProcess *p = tls_process;
    void *msg = NULL;
    pthread_mutex_lock(&g_conc_lock);
    if (p != NULL) msg = mailbox_pop_locked(p);
    pthread_mutex_unlock(&g_conc_lock);
    if (msg != NULL) return tash_result_new(0, (int64_t)(intptr_t)msg);
    return tash_result_new(1, 0);
}

void *tash_process_receive_timeout_raw(int64_t ms) {
    ensure_conc_init();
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
        void *msg = mailbox_pop_locked(p);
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
        pthread_cond_broadcast(&g_conc_cond);
        pthread_mutex_unlock(&g_conc_lock);
        swapcontext(&p->ctx, &tls_scheduler->ctx);
    }
}

void tash_process_sleep_raw(int64_t ms) {
    ensure_conc_init();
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
        pthread_cond_broadcast(&g_conc_cond);
        pthread_mutex_unlock(&g_conc_lock);
        swapcontext(&p->ctx, &tls_scheduler->ctx);
    }
}

void tash_process_yield_raw(void) {
    ensure_conc_init();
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
    swapcontext(&p->ctx, &tls_scheduler->ctx);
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
        char buf[64];
        int n = snprintf(buf, sizeof(buf), "DOWN:%" PRId64 ":noproc", pid);
        void *msg = tash_str_new(buf, n);
        int ok = enqueue_message_locked(self, msg);
        pthread_cond_broadcast(&g_conc_cond);
        pthread_mutex_unlock(&g_conc_lock);
        return ok ? 1 : 0;
    }
    TashMonitor *m = g_monitors;
    while (m != NULL) {
        if (m->watcher_pid == self->pid && m->target_pid == pid) {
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
    node->next = g_monitors;
    g_monitors = node;
    pthread_mutex_unlock(&g_conc_lock);
    return 1;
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
        if (m->watcher_pid == self->pid && m->target_pid == pid) {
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

void tash_process_fail_current(void *reason) {
    TashProcess *p = tls_process;
    if (p == NULL || p->is_main || tls_scheduler == NULL) {
        exit(1);
    }
    pthread_mutex_lock(&g_conc_lock);
    p->failed = 1;
    p->exit_reason = reason;
    p->state = PST_DEAD;
    p->has_deadline = 0;
    const char *msg = str_data_safe(reason);
    notify_monitors_locked(p, msg, str_len_safe(reason));
    pthread_cond_broadcast(&g_conc_cond);
    pthread_mutex_unlock(&g_conc_lock);
    swapcontext(&p->ctx, &tls_scheduler->ctx);
    _exit(1);
}

void tash_process_tick(void) {
    TashProcess *p = tls_process;
    if (p == NULL || p->is_main || tls_scheduler == NULL) return;
    if (p->state != PST_RUNNING) return;
    p->reductions--;
    if (p->reductions > 0) return;
    p->reductions = PROCESS_REDUCTIONS_DEFAULT;
    pthread_mutex_lock(&g_conc_lock);
    p->state = PST_YIELDING;
    p->wait_kind = WAIT_NONE;
    p->has_deadline = 0;
    pthread_mutex_unlock(&g_conc_lock);
    swapcontext(&p->ctx, &tls_scheduler->ctx);
}

void *tash_process_receive_if_raw(void *predicate) {
    ensure_conc_init();
    TashProcess *p = tls_process;
    if (p == NULL) p = &g_main_process;
    void *fn = tash_proc_fn(predicate);
    void *env = tash_proc_env(predicate);
    for (;;) {
        TashMessage *skipped_head = NULL;
        TashMessage *skipped_tail = NULL;
        for (;;) {
            pthread_mutex_lock(&g_conc_lock);
            TashMessage *node = mailbox_pop_node_locked(p);
            pthread_mutex_unlock(&g_conc_lock);
            if (node == NULL) break;
            int8_t ok = ((int8_t (*)(void *, void *))fn)(node->value, env);
            if (ok) {
                pthread_mutex_lock(&g_conc_lock);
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
        }
        pthread_mutex_lock(&g_conc_lock);
        TashMessage *new_head = p->mail_head;
        mailbox_prepend_list_locked(p, skipped_head, skipped_tail);
        if (new_head != NULL) {
            pthread_mutex_unlock(&g_conc_lock);
            continue;
        }
        if (p->is_main) {
            p->state = PST_WAITING;
            pthread_cond_wait(&g_conc_cond, &g_conc_lock);
            p->state = PST_RUNNING;
            pthread_mutex_unlock(&g_conc_lock);
            continue;
        }
        p->state = PST_PARKING;
        p->wake_pending = 0;
        p->wait_kind = WAIT_RECEIVE;
        p->has_deadline = 0;
        pthread_mutex_unlock(&g_conc_lock);
        swapcontext(&p->ctx, &tls_scheduler->ctx);
    }
}
