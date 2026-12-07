/* ds2-threads: what is the running game doing while its save spinner hangs? Three times, a second apart, it attaches
   to the game process (eboot.bin) as a debugger, notes for every thread its name, registers and the values on its
   stack that point into the game's code (base 0x400000), and detaches. Values that repeat across samples show where
   a thread is waiting. Each line goes to the kernel log with the prefix "[ds2t]" and to /data/ds2-threads.txt.

   The game is paused for each sample (a few milliseconds) and continues after; it changes nothing in the game.
   kern.proc doesn't list threads on 13.42 (ENOENT), so ptrace is the way in.

   Send it to the payload loader (port 9021) while the spinner is stuck. */

#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <machine/reg.h>
#include <sys/ptrace.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/wait.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>

#define OUT_FILE    "/data/ds2-threads.txt"
#define SAMPLES     3
#define MAX_THREADS 512
#define STACK_WORDS 512           /* 4 KiB of each thread's stack, from its stack pointer */
#define MAX_HITS    24            /* code addresses kept per thread */
/* shortcut: the game's code range is taken as 0x400000 + 128 MiB (CheatRunner reports base 0x400000 and patches up
   to 0x300b3d0), not read from the memory map; values in its data share the range and show up too. */
#define CODE_LO     0x400000ul
#define CODE_HI     (CODE_LO + 0x8000000ul)

typedef struct notify_request {
  char useless1[45];
  char message[3075];
} notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);

static FILE *out;

static void
note(const char *msg) {
  notify_request_t req;
  memset(&req, 0, sizeof(req));
  strncpy(req.message, msg, sizeof(req.message) - 1);
  sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

static void
say(const char *fmt, ...) {
  char line[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  klog_printf("[ds2t] %s\n", line);
  if(out) fprintf(out, "%s\n", line);
}

/* Root, full capabilities, the debugger's authority and the real filesystem, as ps5-theme's fontscan. */
static int
raise_privileges(void) {
  uint8_t caps[16];
  pid_t pid = getpid();
  memset(caps, 0xff, sizeof(caps));
  if(kernel_set_ucred_authid(pid, 0x4800000000010003l) || kernel_set_ucred_caps(pid, caps) ||
     kernel_set_ucred_uid(pid, 0) || kernel_set_ucred_ruid(pid, 0)) return -1;
  intptr_t root = kernel_get_root_vnode();
  if(!root || kernel_set_proc_rootdir(pid, root) || kernel_set_proc_jaildir(pid, root)) return -1;
  return 0;
}

/* The game's pid (eboot.bin, not exited), from kern.proc.proc walked by each record's size; -1 if none. */
static int
find_game(void) {
  int mib[3] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC};
  size_t len = 0;
  if(sysctl(mib, 3, NULL, &len, NULL, 0) || !len) return -1;
  len += len / 4 + 4096;
  char *buf = malloc(len);
  int pid = -1;
  if(buf && !sysctl(mib, 3, buf, &len, NULL, 0)) {
    size_t need = offsetof(struct kinfo_proc, ki_comm) + COMMLEN + 1;
    for(size_t at = 0; at + need <= len;) {
      const struct kinfo_proc *p = (const void *)(buf + at);
      if(p->ki_structsize < (int)need) break;
      char comm[COMMLEN + 1];
      memcpy(comm, p->ki_comm, COMMLEN);
      comm[COMMLEN] = 0;
      if(p->ki_stat != 5 && !strcmp(comm, "eboot.bin")) pid = p->ki_pid;
      at += (size_t)p->ki_structsize;
    }
  }
  free(buf);
  return pid;
}

typedef struct {
  lwpid_t tid;
  char name[MAXCOMLEN + 1];
  struct reg r;
  int regs_ok, nhits;
  unsigned long hits[MAX_HITS];
} thread_t;

static thread_t threads[MAX_THREADS];
static unsigned long stack[STACK_WORDS];

/* One sample: attach, read every thread, detach (on every path once attached), then print. */
static void
sample(int pid, int s) {
  if(ptrace(PT_ATTACH, pid, NULL, 0)) {
    say("sample %d: attach failed (errno %d)", s, errno);
    return;
  }
  int status;
  if(waitpid(pid, &status, 0) < 0) say("sample %d: wait failed (errno %d), reading anyway", s, errno);

  lwpid_t tids[MAX_THREADS];
  int n = ptrace(PT_GETLWPLIST, pid, (caddr_t)tids, MAX_THREADS);
  int lwp_errno = errno;
  for(int i = 0; i < n && i < MAX_THREADS; i++) {
    thread_t *t = &threads[i];
    memset(t, 0, sizeof(*t));
    t->tid = tids[i];
    struct ptrace_lwpinfo li;
    if(!ptrace(PT_LWPINFO, tids[i], (caddr_t)&li, sizeof(li))) memcpy(t->name, li.pl_tdname, MAXCOMLEN);
    t->regs_ok = !ptrace(PT_GETREGS, tids[i], (caddr_t)&t->r, 0);
    if(!t->regs_ok) continue;
    struct ptrace_io_desc io = {PIOD_READ_D, (void *)t->r.r_rsp, stack, sizeof(stack)};
    if(ptrace(PT_IO, pid, (caddr_t)&io, 0)) continue;
    for(size_t w = 0; w < io.piod_len / sizeof(*stack) && t->nhits < MAX_HITS; w++) {
      if(stack[w] >= CODE_LO && stack[w] < CODE_HI) t->hits[t->nhits++] = stack[w];
    }
  }
  if(ptrace(PT_DETACH, pid, (caddr_t)1, 0)) say("sample %d: DETACH FAILED (errno %d)", s, errno);

  if(n < 0) {
    say("sample %d: thread list failed (errno %d)", s, lwp_errno);
    return;
  }
  say("--- sample %d: %d threads (rax = syscall number while a thread waits in one)", s, n);
  for(int i = 0; i < n && i < MAX_THREADS; i++) {
    thread_t *t = &threads[i];
    if(!t->regs_ok) {
      say("tid %d %s: no registers", t->tid, t->name);
      continue;
    }
    char hits[MAX_HITS * 12 + 1] = "";
    for(int h = 0; h < t->nhits; h++) {
      snprintf(hits + strlen(hits), sizeof(hits) - strlen(hits), " %lx", t->hits[h]);
    }
    say("tid %d %-16s rip=%lx rsp=%lx rax=%lx rdi=%lx rsi=%lx code:%s", t->tid, t->name, (unsigned long)t->r.r_rip,
        (unsigned long)t->r.r_rsp, (unsigned long)t->r.r_rax, (unsigned long)t->r.r_rdi,
        (unsigned long)t->r.r_rsi, hits);
  }
}

int
main(void) {
  if(raise_privileges()) {
    note("ds2-threads: could not get the rights it needs");
    return 1;
  }
  out = fopen(OUT_FILE, "w");
  int pid = find_game();
  if(pid < 0) {
    say("no game running (no eboot.bin)");
    note("ds2-threads: no game running");
    if(out) fclose(out);
    return 1;
  }
  note("ds2-threads: sampling the game's threads");
  say("game pid %d, %d samples 1 s apart", pid, SAMPLES);
  for(int s = 1; s <= SAMPLES; s++) {
    if(s > 1) sleep(1);
    sample(pid, s);
  }
  say("done");
  if(out) fclose(out);
  note("ds2-threads: done, see /data/ds2-threads.txt");
  return 0;
}
