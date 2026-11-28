// stacktest - test suite for the auto-growing stack (given).

#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/memlayout.h"
#include "kernel/riscv.h"
#include "user/user.h"

static char *testname = "???";

static void
err(char *why)
{
  printf("stacktest: %s failed: %s, pid=%d\n", testname, why, getpid());
  exit(1);
}

// address of the i-th page below the page that contains `anchor`
static volatile char *
stack_page(uint64 anchor, int i)
{
  uint64 base = anchor & ~((uint64)PGSIZE - 1);
  return (volatile char *)(base - (uint64)i * PGSIZE);
}

// touch the i-th page below `anchor`: it must be zero-filled, then
// writable.  Pages below `anchor` must be touched in increasing i,
// one page at a time (the no-jump rule).
static void
check_zero_then_write(uint64 anchor, int i, char value)
{
  volatile char *p = stack_page(anchor, i);

  for(int j = 0; j < PGSIZE; j += 64) {
    if(p[j] != 0)
      err("new stack page not zero-filled");
  }
  p[0] = value;
  p[PGSIZE - 1] = value;
  if(p[0] != value || p[PGSIZE - 1] != value)
    err("new stack page not writable");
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
    exit(0);   // reached only if the access did not fault
  }
  if(wait(&status) != pid)
    err("wait failed");
  if(status != -1)
    err("expected the process to be killed by a page fault");
  printf("%s: OK\n", name);
}

// 1. the initial layout itself: sp inside the top stack page, the
//    page below it unmapped (the guard page).
static void
layout_impl(void)
{
  uint64 sp = r_sp();

  if(sp <= STACK_TOP - PGSIZE || sp > STACK_TOP)
    err("sp is not inside the fixed top stack page");
  if(!(pgpte((void *)(STACK_TOP - PGSIZE)) & PTE_V))
    err("initial stack page is not mapped");
  if(pgpte((void *)(STACK_TOP - 2 * PGSIZE)) & PTE_V)
    err("page below the initial stack must be the unmapped guard");
}

// 2. basic downward growth, four pages, contents preserved.
static void
grow_basic_impl(void)
{
  uint64 anchor = r_sp();

  for(int i = 1; i <= 4; i++)
    check_zero_then_write(anchor, i, 'a' + i);

  for(int i = 1; i <= 4; i++) {
    if(*stack_page(anchor, i) != 'a' + i)
      err("stack contents changed after growth");
  }
}

// 3. system calls whose buffers live on grown stack pages:
//    copyout (read), copyin (write), copyinstr (open).
static void
syscall_buffer_impl(void)
{
  uint64 anchor = r_sp();
  int fds[2];
  char zeros[8], out[8];
  volatile char *buf = stack_page(anchor, 1);
  volatile char *path = stack_page(anchor, 2);

  if(pipe(fds) < 0)
    err("pipe failed");
  if(write(fds[1], "grow!", 5) != 5)
    err("pipe write failed");
  if(read(fds[0], (void *)buf, 5) != 5)
    err("read into grown stack page failed");
  if(memcmp((void *)buf, "grow!", 5) != 0)
    err("copyout wrote wrong data");

  memset(zeros, 0, sizeof(zeros));
  if(write(fds[1], (void *)path, sizeof(zeros)) != sizeof(zeros))
    err("write from grown stack page failed");
  if(read(fds[0], out, sizeof(out)) != sizeof(out))
    err("pipe readback failed");
  if(memcmp(out, zeros, sizeof(out)) != 0)
    err("copyin read unexpected data");

  // copyinstr maps and reads from a fresh zero-filled stack page
  open((char *)stack_page(anchor, 3), 0);
  if(*stack_page(anchor, 3) != 0)
    err("copyinstr did not map a zero-filled stack page");
  *stack_page(anchor, 3) = 'p';
  if(*stack_page(anchor, 3) != 'p')
    err("copyinstr-mapped stack page not writable");

  close(fds[0]);
  close(fds[1]);
}

// 4. a system-call buffer that straddles a page boundary: the first
//    part lies in the mapped stack page, the second part in the
//    guard page.  copyout must grow the stack page by page.
static void
straddle_impl(void)
{
  uint64 anchor = r_sp();
  uint64 top = anchor & ~((uint64)PGSIZE - 1);
  volatile char *buf = (volatile char *)(top - 100);
  char expect[200];
  int fds[2];

  for(int i = 0; i < 200; i++)
    expect[i] = '0' + (i % 10);

  if(pipe(fds) < 0)
    err("pipe failed");
  if(write(fds[1], expect, sizeof(expect)) != sizeof(expect))
    err("pipe write failed");
  if(read(fds[0], (void *)buf, sizeof(expect)) != sizeof(expect))
    err("read into straddling buffer failed");
  for(int i = 0; i < 200; i++) {
    if(buf[i] != expect[i])
      err("straddling buffer has wrong contents");
  }

  close(fds[0]);
  close(fds[1]);
}

// 5. a fault that skips over the guard page must be rejected.
static void
reject_gap_impl(void)
{
  volatile char *gap = stack_page(r_sp(), 2);

  *gap = 1;   // page 1 below sp was never touched: this must kill
}

// 6. growth beyond MAX_STACK_PAGES must be rejected.
static void
reject_overflow_impl(void)
{
  uint64 anchor = r_sp();
  int max_growth = MAX_STACK_PAGES - USERSTACK;

  for(int i = 1; i <= max_growth; i++)
    check_zero_then_write(anchor, i, 'A');
  *stack_page(anchor, max_growth + 1) = 1;   // must kill
}

// 7. stack growth must not break the lazy heap.
static void
heap_still_lazy_impl(void)
{
  uint64 anchor = r_sp();
  char *heap;

  check_zero_then_write(anchor, 1, 's');

  heap = sbrklazy(3 * PGSIZE);
  if(heap == 0 || heap == (char *)SBRK_ERROR)
    err("sbrklazy failed");
  for(int i = 0; i < 3; i++) {
    heap[i * PGSIZE] = 'h' + i;
    if(heap[i * PGSIZE] != 'h' + i)
      err("lazy heap page not writable");
  }
}

// 8. fork with a grown stack: child inherits stack contents and can
//    keep growing; the two stacks are independent.
static void
fork_preserves_impl(void)
{
  uint64 anchor = r_sp();
  int pid, status;
  volatile char *page1 = stack_page(anchor, 1);
  volatile char *page2 = stack_page(anchor, 2);
  volatile char *page3 = stack_page(anchor, 3);

  check_zero_then_write(anchor, 1, 'x');
  check_zero_then_write(anchor, 2, 'y');

  pid = fork();
  if(pid < 0)
    err("fork failed");
  if(pid == 0) {
    if(*page1 != 'x' || *page2 != 'y')
      err("child lost inherited stack state");
    if(*page3 != 0)
      err("child stack growth page not zero-filled");
    *page3 = 'z';
    if(*page3 != 'z')
      err("child stack growth page not writable");
    exit(0);
  }

  wait(&status);
  if(status != 0)
    err("child failed");
  if(*page1 != 'x' || *page2 != 'y')
    err("parent stack state changed after fork");
  if(*page3 != 0)
    err("parent next growth page was modified by child");
  *page3 = 'p';
  if(*page3 != 'p')
    err("parent could not keep growing after fork");
}

// 9. the heap must not grow into the stack window: growing up to
//    STACK_LIMIT succeeds, anything beyond fails, and the top heap
//    page is still usable afterwards.
static void
heap_collision_impl(void)
{
  uint64 brk;
  volatile char *last;

  // walk the break lazily up to STACK_LIMIT (sbrk takes an int, so
  // take 1GB steps)
  for(;;) {
    brk = (uint64)sbrk(0);
    if(brk >= STACK_LIMIT)
      break;
    uint64 step = STACK_LIMIT - brk;
    if(step > (1 << 30))
      step = 1 << 30;
    if(sbrklazy((int)step) == (char *)SBRK_ERROR)
      err("growing the heap toward STACK_LIMIT failed");
  }
  if(brk != STACK_LIMIT)
    err("sbrk(0) is not STACK_LIMIT after growth");

  if(sbrklazy(PGSIZE) != (char *)SBRK_ERROR)
    err("sbrklazy grew into the stack window");
  if(sbrk(PGSIZE) != (char *)SBRK_ERROR)
    err("sbrk grew into the stack window");

  last = (volatile char *)(STACK_LIMIT - PGSIZE);
  *last = 'k';   // lazy page below the limit must still materialize
  if(*last != 'k')
    err("top heap page unusable");
}

// 10. exec with a huge argv: the argument strings must be copied
//     onto the new fixed-high stack, spanning more than one page.
static char bigargs_storage[31][260];
static char *bigargv[32];

static void
exec_bigargv_impl(void)
{
  for(int i = 0; i < 31; i++) {
    memset(bigargs_storage[i], 'a' + (i % 26), 258);
    bigargs_storage[i][258] = 0;
    bigargv[i] = bigargs_storage[i];
  }
  bigargv[31] = 0;

  exec("echo", bigargv);
  err("exec failed");
}

int
main(int argc, char *argv[])
{
  run_expect_success("layout", layout_impl);
  run_expect_success("grow-basic", grow_basic_impl);
  run_expect_success("grow-syscall-buffer", syscall_buffer_impl);
  run_expect_success("straddle-buffer", straddle_impl);
  run_expect_killed("reject-gap", reject_gap_impl);
  run_expect_killed("reject-overflow", reject_overflow_impl);
  run_expect_success("heap-still-lazy", heap_still_lazy_impl);
  run_expect_success("fork-preserves-state", fork_preserves_impl);
  run_expect_success("heap-stack-collision", heap_collision_impl);
  run_expect_success("exec-bigargv", exec_bigargv_impl);
  printf("stacktest: all tests succeeded\n");
  exit(0);
}
