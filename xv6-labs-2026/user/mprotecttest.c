// mprotecttest - test suite for the mprotect() system call (given).

#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/memlayout.h"
#include "kernel/riscv.h"
#include "kernel/mman.h"
#include "user/user.h"

static char *testname = "???";

static void
err(char *why)
{
  printf("mprotecttest: %s failed: %s, pid=%d\n", testname, why, getpid());
  exit(1);
}

static void
run_expect_success(char *name, void (*fn)(void))
{
  int pid, status;

  printf("%s starting\n", name);
  testname = name;
  pid = fork();
  if(pid < 0)
    err("fork failed");
  if(pid == 0) {
    fn();
    exit(0);
  }
  if(wait(&status) != pid)
    err("wait failed");
  if(status != 0)
    err("test exited abnormally");
  printf("%s: OK\n", name);
}

static void
run_expect_killed(char *name, void (*fn)(void))
{
  int pid, status;

  printf("%s starting\n", name);
  testname = name;
  pid = fork();
  if(pid < 0)
    err("fork failed");
  if(pid == 0) {
    fn();
    // if the access did not fault, we get here -- test fails via
    // a clean exit status of 0, which the parent rejects
    exit(0);
  }
  if(wait(&status) != pid)
    err("wait failed");
  if(status != -1)
    err("expected the process to be killed by a page fault");
  printf("%s: OK\n", name);
}

// 1. read-only page: reads still work, writes are killed.
static void
ro_write_impl(void)
{
  volatile char *p = sbrk(PGSIZE);

  if(p == 0 || p == (char *)SBRK_ERROR)
    exit(1);
  p[100] = 'x';
  if(mprotect((void *)p, PGSIZE, PROT_READ) != 0)
    exit(2);
  if(p[100] != 'x')   // read must still succeed
    exit(3);
  p[100] = 'y';       // must be killed here
  exit(0);            // reached only if the store did not fault
}

// 2. PROT_NONE page: any access is killed.
static void
none_read_impl(void)
{
  volatile char *p = sbrk(PGSIZE);

  if(p == 0 || p == (char *)SBRK_ERROR)
    exit(1);
  p[0] = 'x';
  if(mprotect((void *)p, PGSIZE, PROT_NONE) != 0)
    exit(2);
  volatile char c = p[0];   // must be killed here
  (void)c;
  exit(0);                  // reached only if the load did not fault
}

// 3. execute-only page: reads are killed (Sv39 allows X-only leaf
//    PTEs; reading must fault).
static void
xonly_read_impl(void)
{
  volatile char *p = sbrk(PGSIZE);

  if(p == 0 || p == (char *)SBRK_ERROR)
    exit(1);
  p[0] = 'x';
  if(mprotect((void *)p, PGSIZE, PROT_EXEC) != 0)
    exit(2);
  volatile char c = p[0];   // must be killed here
  (void)c;
  exit(0);                  // reached only if the load did not fault
}

// 4. W^X combinations must be rejected, as must bad arguments and
//    ranges that contain unmapped (lazy) pages or live above p->sz.
static void
rejected_impl(void)
{
  char *p = sbrk(PGSIZE);
  char *l;

  if(p == 0 || p == (char *)SBRK_ERROR)
    err("sbrk failed");
  p[0] = 'x';

  if(mprotect(p, PGSIZE, PROT_READ | PROT_WRITE | PROT_EXEC) != -1)
    err("R|W|X accepted (W^X violation)");
  if(mprotect(p, PGSIZE, PROT_WRITE | PROT_EXEC) != -1)
    err("W|X accepted (W^X violation)");

  if(mprotect(p + 16, PGSIZE, PROT_READ) != -1)
    err("unaligned addr accepted");
  if(mprotect(p, 0, PROT_READ) != -1)
    err("len == 0 accepted");
  if(mprotect(p, PGSIZE, 0x8) != -1)
    err("unknown prot bit accepted");

  l = sbrklazy(4 * PGSIZE);
  if(l == 0 || l == (char *)SBRK_ERROR)
    err("sbrklazy failed");
  if(mprotect(l, PGSIZE, PROT_READ) != -1)
    err("range with lazy-unmapped page accepted");
  l[0] = 'l';
  if(mprotect(l, PGSIZE, PROT_READ) != 0)
    err("mapped lazy page rejected");
  if(mprotect(l + PGSIZE, 3 * PGSIZE, PROT_READ) != -1)
    err("range with still-unmapped lazy page accepted");

  if(mprotect((void *)USYSCALL, PGSIZE, PROT_READ) != -1)
    err("USYSCALL page accepted");
  if(mprotect((void *)TRAPFRAME, PGSIZE, PROT_READ) != -1)
    err("TRAPFRAME page accepted");
  if(mprotect((void *)TRAMPOLINE, PGSIZE, PROT_READ) != -1)
    err("TRAMPOLINE page accepted");
}

// 5. protection round-trips and multi-page ranges.
static void
roundtrip_impl(void)
{
  char *p = sbrk(2 * PGSIZE);

  if(p == 0 || p == (char *)SBRK_ERROR)
    err("sbrk failed");
  p[0] = 'a';
  p[2 * PGSIZE - 1] = 'b';

  if(mprotect(p, PGSIZE + 1, PROT_READ) != 0)  // len rounds up to 2 pages
    err("protect 2 pages failed");
  if(p[0] != 'a' || p[2 * PGSIZE - 1] != 'b')
    err("reads failed under PROT_READ");

  if(mprotect(p, 2 * PGSIZE, PROT_READ | PROT_WRITE) != 0)
    err("restore failed");
  p[0] = 'c';
  p[2 * PGSIZE - 1] = 'd';
  if(p[0] != 'c' || p[2 * PGSIZE - 1] != 'd')
    err("writes failed after restore");
}

int
main(int argc, char *argv[])
{
  run_expect_killed("protect-readonly-then-write", ro_write_impl);
  run_expect_killed("protect-none-then-read", none_read_impl);
  run_expect_killed("protect-exec-only-then-read", xonly_read_impl);
  run_expect_success("invalid-arguments-rejected", rejected_impl);
  run_expect_success("roundtrip", roundtrip_impl);
  printf("mprotecttest: all tests succeeded\n");
  exit(0);
}
