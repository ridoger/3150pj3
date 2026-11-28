// Protection flags for mprotect().  These are ABI constants;
// the kernel translates them to hardware PTE_R/PTE_W/PTE_X bits.

#define PROT_NONE  0x0
#define PROT_READ  0x1
#define PROT_WRITE 0x2
#define PROT_EXEC  0x4
