// pgdump - dump the leaf PTEs of the running process (given tool;
// do not modify).
//
// Usage:
//   pgdump           auto mode: dump [0, heap end) plus the fixed high
//                    pages (USYSCALL, TRAPFRAME, TRAMPOLINE)
//   pgdump HEX N     manual mode: dump N pages starting at HEX
//                    (useful for inspecting the stack window after
//                    the stack task is implemented)
//
// Before dumping, pgdump arranges its own address space so that the
// dump shows every interesting case:
//   - sbrk    (eager): 4 pages allocated, 2 touched
//   - sbrklazy (lazy): 6 pages reserved,  2 touched (untouched pages
//                      have pte == 0)
//   - bss:            4 pages, 2 touched (untouched pages are mapped
//                      with D == 0)

#include "kernel/param.h"
#include "kernel/types.h"
#include "kernel/riscv.h"
#include "kernel/memlayout.h"
#include "kernel/vm.h"
#include "user/user.h"

#define EAGER_PAGES 4
#define LAZY_PAGES 6
#define BSS_PAGES 4

static char bssarr[BSS_PAGES * PGSIZE] __attribute__((aligned(PGSIZE)));

static uint64
xtoi(const char *s)
{
  uint64 v = 0;
  while(*s) {
    char c = *s++;
    uint64 d;
    if(c >= '0' && c <= '9')
      d = c - '0';
    else if(c >= 'a' && c <= 'f')
      d = c - 'a' + 10;
    else if(c >= 'A' && c <= 'F')
      d = c - 'A' + 10;
    else
      return 0;
    v = v * 16 + d;
  }
  return v;
}

static void
permstr(uint64 pte, char *buf)
{
  int i = 0;
  if(pte & PTE_V) buf[i++] = 'V';
  if(pte & PTE_R) buf[i++] = 'R';
  if(pte & PTE_W) buf[i++] = 'W';
  if(pte & PTE_X) buf[i++] = 'X';
  if(pte & PTE_U) buf[i++] = 'U';
  if(pte & PTE_A) buf[i++] = 'A';
  if(pte & PTE_D) buf[i++] = 'D';
  buf[i] = 0;
}

static void
print_pte(uint64 va)
{
  char perms[9];
  uint64 pte = pgpte((void *)va);
  permstr(pte, perms);
  if(pte & PTE_V)
    printf("va 0x%lx pte 0x%lx pa 0x%lx perm 0x%lx (%s)\n",
           va, pte, PTE2PA(pte), PTE_FLAGS(pte), perms);
  else
    printf("va 0x%lx pte 0x%lx (not mapped)\n", va, pte);
}

static void
setup_address_space(void)
{
  char *e, *l;
  int i;

  // eager heap: all pages allocated immediately
  e = sbrk(EAGER_PAGES * PGSIZE);
  if(e == 0 || e == (char *)SBRK_ERROR) {
    printf("pgdump: sbrk failed\n");
    exit(1);
  }
  e[0] = 'e';
  e[2 * PGSIZE] = 'e';   // leave pages 1 and 3 untouched

  // lazy heap: only raises p->sz; untouched pages have pte == 0
  l = sbrklazy(LAZY_PAGES * PGSIZE);
  if(l == 0 || l == (char *)SBRK_ERROR) {
    printf("pgdump: sbrklazy failed\n");
    exit(1);
  }
  l[0] = 'l';
  l[3 * PGSIZE] = 'l';   // leave pages 1, 2, 4, 5 untouched

  // bss: mapped at exec time; only user stores set the D bit
  bssarr[0] = 'b';
  bssarr[2 * PGSIZE] = 'b';
  for(i = 0; i < BSS_PAGES * PGSIZE; i += PGSIZE) {
    if(bssarr[i] != 0 && bssarr[i] != 'b') {
      printf("pgdump: bss not zero-filled?\n");
      exit(1);
    }
  }
}

int
main(int argc, char *argv[])
{
  if(argc == 3) {
    // manual mode: pgdump HEX N
    uint64 start = xtoi(argv[1]);
    uint64 n = xtoi(argv[2]);
    printf("pgdump: manual dump of %lx pages at 0x%lx\n", n, start);    for(uint64 i = 0; i < n; i++)
      print_pte(start + i * PGSIZE);
    exit(0);
  }

  setup_address_space();

  printf("pgdump: [0, heap end) -- text/data/bss/heap, base layout stack\n");
  uint64 sz = (uint64)sbrk(0);
  for(uint64 va = 0; va < PGROUNDUP(sz); va += PGSIZE)
    print_pte(va);

  printf("pgdump: fixed high pages\n");
  print_pte(USYSCALL);
  print_pte(TRAPFRAME);
  print_pte(TRAMPOLINE);

  // the USYSCALL page lets getpid() avoid the ecall path entirely
  printf("pgdump: getpid()=%d ugetpid()=%d (one traps, one does not)\n",
         getpid(), ugetpid());

  printf("pgdump: full page-table tree via vmprint():\n");
  vmprint();

  printf("pgdump: OK\n");
  exit(0);
}
