/* ds2-state: the game's process state, read-only. For eboot.bin and every payload.elf it logs pid, parent (a traced
   process's parent is its debugger), state (4 = stopped), flags (0x800 traced, 0x20000 stopped by a signal, 0x40000
   stopped for the debugger) and pending signals (bit n-1 = signal n; SIGTRAP is 0x10). Prefix "[ds2st]". */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <ps5/kernel.h>
#include <ps5/klog.h>

int
main(void) {
  int mib[3] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC};
  size_t len = 0;
  if(sysctl(mib, 3, NULL, &len, NULL, 0) || !len) {
    klog_printf("[ds2st] kern.proc failed\n");
    return 1;
  }
  len += len / 4 + 4096;
  char *buf = malloc(len);
  if(!buf || sysctl(mib, 3, buf, &len, NULL, 0)) {
    klog_printf("[ds2st] kern.proc failed\n");
    return 1;
  }
  size_t need = offsetof(struct kinfo_proc, ki_comm) + COMMLEN + 1;
  for(size_t at = 0; at + need <= len;) {
    const struct kinfo_proc *p = (const void *)(buf + at);
    if(p->ki_structsize < (int)need) break;
    char comm[COMMLEN + 1];
    memcpy(comm, p->ki_comm, COMMLEN);
    comm[COMMLEN] = 0;
    if(!strcmp(comm, "eboot.bin") || strstr(comm, "payload"))
      klog_printf("[ds2st] %s pid %d parent %d state %d flags %lx pending %x\n", comm, p->ki_pid, p->ki_ppid,
                  (int)p->ki_stat, (unsigned long)p->ki_flag, p->ki_siglist.__bits[0]);
    at += (size_t)p->ki_structsize;
  }
  klog_printf("[ds2st] done\n");
  free(buf);
  return 0;
}
