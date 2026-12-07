/* ds2-saveapi: which save-data function is the "api_id: 6" the system log shows failing after every manual save of
   the running game? For a list of libSceSaveData function names it finds each one in the game process and reads the
   start of its code, then lists the small numbers the code loads into registers (mov reg, imm32). Each function logs
   its api_id, so its number should be among them; known ones (SetParam 9, GetParam 10, Backup 41) check the method.
   Output goes to the kernel log with the prefix "[ds2a]" and to /data/ds2-saveapi.txt.

   Read-only: it reads the game's memory without stopping or changing it. Send it to port 9021 with the game running. */

#include <stdarg.h>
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
#include <ps5/mdbg.h>

#define OUT_FILE  "/data/ds2-saveapi.txt"
#define CODE_LEN  768
#define MAX_IMMS  16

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
  klog_printf("[ds2a] %s\n", line);
  if(out) fprintf(out, "%s\n", line);
}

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

/* The "mov r32, imm32" loads of small numbers (1..255) in code[0..len), as "reg=value@offset", stopping at the end of
   the function (a ret followed by int3 padding). Returns how many were written to buf. */
static int
small_immediates(const uint8_t *code, size_t len, char *buf, size_t size) {
  static const char *const regs[16] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi",
                                       "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d"};
  int n = 0;
  buf[0] = 0;
  for(size_t i = 0; i + 5 <= len && n < MAX_IMMS; i++) {
    if(code[i] == 0xc3 && i + 1 < len && code[i + 1] == 0xcc) break;
    int rex_b = i > 0 && code[i - 1] == 0x41;
    if(code[i] < 0xb8 || code[i] > 0xbf) continue;
    uint32_t v;
    memcpy(&v, code + i + 1, 4);
    if(v == 0 || v > 255) continue;
    snprintf(buf + strlen(buf), size - strlen(buf), " %s=%u@%zx", regs[(code[i] - 0xb8) + (rex_b ? 8 : 0)], v, i);
    n++;
  }
  return n;
}

static const char *const names[] = {
  /* known numbers, to check the method */
  "sceSaveDataSetParam", "sceSaveDataGetParam", "sceSaveDataBackup", "sceSaveDataPrepare", "sceSaveDataMount2",
  "sceSaveDataMount3", "sceSaveDataMount5", "sceSaveDataUmount", "sceSaveDataUmount2", "sceSaveDataSaveIcon",
  /* candidates for 6: (userId, titleId, dirName) */
  "sceSaveDataCheckBackupData", "sceSaveDataCheckBackupDataForCdlg", "sceSaveDataCheckBackupDataInternal",
  "sceSaveDataRestoreBackupData", "sceSaveDataRestoreBackupDataForCdlg", "sceSaveDataDelete", "sceSaveDataDelete5",
  "sceSaveDataDirNameSearch", "sceSaveDataDirNameSearchInternal", "sceSaveDataGetEventResult",
  "sceSaveDataGetMountInfo", "sceSaveDataGetSaveDataCount", "sceSaveDataIsMounted", "sceSaveDataGetAllSize",
  "sceSaveDataGetProgress", "sceSaveDataClearProgress", "sceSaveDataGetAppLaunchedUser", "sceSaveDataTerminate",
  "sceSaveDataInitialize", "sceSaveDataInitialize2", "sceSaveDataInitialize3", "sceSaveDataLoadIcon",
  "sceSaveDataUmountWithBackup", "sceSaveDataTransferringMount", "sceSaveDataGetSaveDataMemory",
  "sceSaveDataSetSaveDataMemory", "sceSaveDataSetupSaveDataMemory", "sceSaveDataSyncSaveDataMemory",
  "sceSaveDataGetEventInfo", "sceSaveDataRegisterEventCallback", "sceSaveDataCheckSaveDataBroken",
  "sceSaveDataGetSaveDataRootDir", "sceSaveDataGetSaveDataRootPath", "sceSaveDataGetMountedSaveDataCount",
  "sceSaveDataCheckCloudData", "sceSaveDataDownload", "sceSaveDataUpload", "sceSaveDataGetUpdatedDataCount",
  "sceSaveDataCommit", "sceSaveDataGetFormat", "sceSaveDataCreateUploadData", "sceSaveDataDeleteAllUser",
};

int
main(void) {
  if(raise_privileges()) {
    note("ds2-saveapi: could not get the rights it needs");
    return 1;
  }
  out = fopen(OUT_FILE, "w");
  char imms[MAX_IMMS * 24];
  /* self-check of the scanner: mov edi,6; mov r8d,9; mov eax,0x1000 (too big); ret; int3; mov ecx,7 (after the end) */
  static const uint8_t probe[] = {0xbf, 6, 0, 0, 0, 0x41, 0xb8, 9, 0, 0, 0, 0xb8, 0, 0x10, 0, 0, 0xc3, 0xcc,
                                  0xb9, 7, 0, 0, 0};
  small_immediates(probe, sizeof(probe), imms, sizeof(imms));
  if(strcmp(imms, " edi=6@0 r8d=9@6")) {
    say("self-check failed: got '%s'", imms);
    if(out) fclose(out);
    return 1;
  }
  int pid = find_game();
  if(pid < 0) {
    say("no game running (no eboot.bin)");
    if(out) fclose(out);
    return 1;
  }
  static const char *const libs[] = {"libSceSaveData.native.sprx", "libSceSaveData.sprx", "libSceSaveData.native",
                                     "libSceSaveData"};
  uint32_t handle = 0;
  const char *lib = NULL;
  for(size_t i = 0; i < sizeof(libs) / sizeof(*libs) && !lib; i++) {
    if(!kernel_dynlib_handle(pid, libs[i], &handle)) lib = libs[i];
  }
  if(!lib) {
    say("game pid %d: libSceSaveData not found by any of its names", pid);
    if(out) fclose(out);
    return 1;
  }
  say("game pid %d, %s handle %u base %lx", pid, lib, handle, (unsigned long)kernel_dynlib_mapbase_addr(pid, handle));

  static uint8_t code[CODE_LEN];
  for(size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
    intptr_t addr = kernel_dynlib_dlsym(pid, handle, names[i]);
    if(!addr) continue;
    if(mdbg_copyout(pid, addr, code, sizeof(code))) {
      say("%-36s %lx: cannot read", names[i], (unsigned long)addr);
      continue;
    }
    /* a thunk (jmp rel32 first): look at its target instead */
    intptr_t at = addr;
    if(code[0] == 0xe9) {
      int32_t rel;
      memcpy(&rel, code + 1, 4);
      at = addr + 5 + rel;
      if(mdbg_copyout(pid, at, code, sizeof(code))) continue;
    }
    small_immediates(code, sizeof(code), imms, sizeof(imms));
    say("%-36s %lx%s:%s", names[i], (unsigned long)addr, at != addr ? " (via jmp)" : "", imms);
  }
  say("done");
  if(out) fclose(out);
  note("ds2-saveapi: done, see /data/ds2-saveapi.txt");
  return 0;
}
