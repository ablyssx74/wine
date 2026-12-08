/*
 * x86-64 signal handling routines
 *
 * Copyright 1999, 2005 Alexandre Julliard
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#if 0
#pragma makedep unix
#endif

#ifdef __x86_64__

#include "config.h"

#include <assert.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/types.h>
#include <sys/mman.h>
#include <unistd.h>
#ifdef HAVE_LINK_H
# include <link.h>
#endif
#ifdef HAVE_MACHINE_SYSARCH_H
# include <machine/sysarch.h>
#endif
#ifdef HAVE_SYS_AUXV_H
# include <sys/auxv.h>
#endif
#ifdef HAVE_SYS_PARAM_H
# include <sys/param.h>
#endif
#ifdef HAVE_SYS_PRCTL_H
# include <sys/prctl.h>
#endif
#ifdef HAVE_SYSCALL_H
# include <syscall.h>
#else
# ifdef HAVE_SYS_SYSCALL_H
#  include <sys/syscall.h>
# endif
#endif
#ifdef HAVE_SYS_SIGNAL_H
# include <sys/signal.h>
#endif
#ifdef HAVE_SYS_UCONTEXT_H
# include <sys/ucontext.h>
#endif
#ifdef __APPLE__
# include <mach/mach.h>
/* _thread_set_tsd_base is private API for setting GSBASE, added in macOS 10.12.
 * It's a small thunk that sets %eax, zeroes %esi, and does the syscall (which clobbers
 * %rcx and %r11).
 * See https://github.com/apple-oss-distributions/xnu/blob/main/libsyscall/custom/custom.s
 * or libsystem_kernel.dylib.
 * Note that the dispatchers do the syscall directly to avoid using the stack.
 */
extern void _thread_set_tsd_base(uint64_t);
#endif

#ifdef __HAIKU__
# include <SupportDefs.h>
# include <image.h>
#if 0
# include <private/system/syscalls.h>
# include <private/system/arch/x86/arch_thread_defs.h>
#else
#define THREAD_SYSCALLS			"thread"
#define THREAD_SET_GS_BASE		1

extern status_t		_kern_generic_syscall(const char *subsystem, uint32 function,
                                              void *buffer, size_t bufferSize);
#endif
/* 32-bit (WoW64) code needs %fs to point at the 32-bit TEB while it runs, and the Unix side needs it to point at Haiku's
 * thread storage. Haiku keeps the %fs base of a thread in the kernel and reloads it at every context switch, so switching it
 * has to go through the kernel. Three ways, tried in this order:
 *  - a kernel with support of its own (RenkuOS from late November 2026): the team has a local descriptor table and a
 *    thread keeps its FS selector, so each WoW64 thread loads an LDT selector for its TEB, as on Linux, and sets the
 *    selector back to 0 for the Unix side. The call numbers and the LDT structure are that kernel's; this follows the WoW64
 *    patch of the RenkuOS Wine port (github.com/rations/renku-wine-port).
 *  - the wine_compat add-on (a drop-in kernel driver that finds the field by itself),
 *  - THREAD_SET_FS_BASE of a locally patched kernel. */
# include <fcntl.h>
# include <pthread.h>
# include <Drivers.h>
# define HAIKU_PATCHED_SET_FS_BASE            2   /* the locally patched kernel's */
# define HAIKU_THREAD_SET_LDT_ENTRY           2   /* the calls of a kernel with support of its own */
# define HAIKU_THREAD_SET_FS_BASE             3
# define HAIKU_THREAD_GET_FS_BASE             4
# define HAIKU_LDT_ENTRY_COUNT                8192
struct haiku_ldt_entry { uint32 index; uint32 descriptor[2]; };
# define WINE_COMPAT_SET_THREAD_FS_BASE       (B_DEVICE_OP_CODES_END + 4)
# define WINE_COMPAT_STATUS                   (B_DEVICE_OP_CODES_END + 1)
# define WINE_COMPAT_PROBE                    (B_DEVICE_OP_CODES_END + 5)
# define WINE_COMPAT_GET_FS_BASE              (B_DEVICE_OP_CODES_END + 3)
extern status_t _kern_ioctl(int fd, uint32 op, void *buffer, size_t length);

struct wine_compat_probe { uint32 samples, candidates; int32 offset; };
struct wine_compat_status { uint32 version, patched; int32 calls, compat_frames; };
static int haiku_fs_no_hook;   /* the add-on is there but could not install its signal hook on this kernel */
static int haiku_fs_mode;      /* 0: none, 1: patched kernel's call, 2: wine_compat add-on, 3: the kernel's LDT support */
static int haiku_fs_no_ldt;    /* the kernel keeps FS per thread but has no LDT: too old, and the add-on must not be used */
static int haiku_fs_fd = -1;

/* The kernel takes one system-wide lock for every generic syscall. A thread that finds it taken is put to sleep and woken
 * again, which costs far more than the call: measured on RenkuOS +2088, 0.5 us for one thread alone and 26 us with two at
 * once, and a 32-bit game with three busy threads ran at 4 frames a second. So the threads of a process take turns here,
 * spinning for the moment the call takes, and the kernel's lock is nearly always free. The turn is only a hint: after a
 * bounded wait a thread calls anyway, so nothing hangs if the holder was preempted, killed, or is this thread, interrupted
 * by a signal. */
static uint64 haiku_fs_turn;   /* 0, or when the holder took it */

static void haiku_fs_syscall( uint32 function, uint64 *value )
{
    uint64 first = __atomic_load_n( &haiku_fs_turn, __ATOMIC_RELAXED ), mine = __builtin_ia32_rdtsc() | 1, held;
    int spins;

    for (spins = 0; spins < 20000; spins++)
    {
        held = 0;
        if (!__atomic_load_n( &haiku_fs_turn, __ATOMIC_RELAXED ) &&
            __atomic_compare_exchange_n( &haiku_fs_turn, &held, mine, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED )) break;
        __asm__ __volatile__( "pause" );
    }
    _kern_generic_syscall( THREAD_SYSCALLS, function, value, sizeof(*value) );
    /* free our own turn; or, if one holder kept it for the whole of our wait, free that one: its thread may be gone */
    held = spins < 20000 ? mine : first;
    if (held) __atomic_compare_exchange_n( &haiku_fs_turn, &held, 0, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED );
}

/* called from the dispatchers with %fs pointing at either TEB: no errno, no TLS, nothing that reads %fs. With the kernel's
 * own support (mode 3) it is only ever called to get the Unix side's thread storage back, which selector 0 gives. */
void __attribute__((used)) haiku_set_fs_base( void *base )
{
    uint64 value = (uint64)base;
    if (haiku_fs_mode == 3)
    {
        unsigned short sel;
        __asm__ volatile( "movw %%fs,%0" : "=r" (sel) );
        value = 0;  /* the thread's own storage; this also loads selector 0 */
        if (sel) haiku_fs_syscall( HAIKU_THREAD_SET_FS_BASE, &value );
    }
    else if (haiku_fs_mode == 1) haiku_fs_syscall( HAIKU_PATCHED_SET_FS_BASE, &value );
    else if (haiku_fs_mode == 2) _kern_ioctl( haiku_fs_fd, WINE_COMPAT_SET_THREAD_FS_BASE, &value, sizeof(value) );
}

/* the %fs base the thread has right now (0 if the host does not tell) */
static unsigned long haiku_get_fs_base(void)
{
    uint64 value = 0;
    if (haiku_fs_mode == 2) _kern_ioctl( haiku_fs_fd, WINE_COMPAT_GET_FS_BASE, &value, sizeof(value) );
    return value;
}

static void *haiku_probe_thread( void *arg )
{
    _kern_ioctl( haiku_fs_fd, WINE_COMPAT_PROBE, arg, sizeof(struct wine_compat_probe) );
    return NULL;
}

/* returns 0 if %fs cannot be switched (no 32-bit programs then) */
static int haiku_init_fs_base(void)
{
    struct wine_compat_probe probe = { 0 };
    uint64 native;
    pthread_t thread;
    int fd;

    /* the kernel's own support comes first: the add-on must not be opened on such a kernel */
    if (!_kern_generic_syscall( THREAD_SYSCALLS, HAIKU_THREAD_GET_FS_BASE, &native, sizeof(native) ))
    {
        struct haiku_ldt_entry empty = { HAIKU_LDT_ENTRY_COUNT - 1, { 0, 0 } };  /* clears an entry nothing uses */

        if (_kern_generic_syscall( THREAD_SYSCALLS, HAIKU_THREAD_SET_LDT_ENTRY, &empty, sizeof(empty) ))
        {
            haiku_fs_no_ldt = 1;
            return 0;
        }
        haiku_fs_mode = 3;
        return 1;
    }

    fd = open( "/dev/misc/wine_compat", O_RDWR | O_CLOEXEC );
    if (fd >= 0)
    {
        haiku_fs_fd = fd;
        /* the add-on needs two threads to be sure where the field is (it remembers it afterwards) */
        _kern_ioctl( fd, WINE_COMPAT_PROBE, &probe, sizeof(probe) );
        if (probe.offset < 0 && !pthread_create( &thread, NULL, haiku_probe_thread, &probe ))
            pthread_join( thread, NULL );
        _kern_ioctl( fd, WINE_COMPAT_PROBE, &probe, sizeof(probe) );
        if (probe.offset >= 0)
        {
            /* without the signal hook, the first fault in 32-bit code would hang the thread */
            struct wine_compat_status status = { 0 };
            _kern_ioctl( fd, WINE_COMPAT_STATUS, &status, sizeof(status) );
            if (!status.patched)
            {
                haiku_fs_no_hook = 1;
                close( fd );
                haiku_fs_fd = -1;
                return 0;
            }
            haiku_fs_mode = 2;
            return 1;
        }
        close( fd );
        haiku_fs_fd = -1;
    }
    __asm__( "movq %%fs:0,%0" : "=r" (native) );
    if (!_kern_generic_syscall( THREAD_SYSCALLS, HAIKU_PATCHED_SET_FS_BASE, &native, sizeof(native) ))
    {
        haiku_fs_mode = 1;
        return 1;
    }
    return 0;
}

/* Haiku's kernel does not turn an int3 into SIGTRAP (a team without a debugger is killed by debug_server), and Wine used to be
 * the debugger of every process for that, which makes the kernel clear the vector registers each time a signal handler returns.
 * The wine_int3 add-on does what a Linux kernel does for the teams that open its device and ask: it puts the instruction
 * pointer after the int3 and sends the thread SIGTRAP. The device stays open as long as the process lives (the mark ends when
 * it is closed). Nothing happens without the add-on. WINE_HAIKU_INT3=0 does not ask for it. */
#define WINE_INT3_MARK  (B_DEVICE_OP_CODES_END + 3)
static void haiku_init_int3(void)
{
    const char *env = getenv( "WINE_HAIKU_INT3" );
    int fd;

    if (env && env[0] == '0') return;
    if ((fd = open( "/dev/misc/wine_int3", O_RDWR | O_CLOEXEC )) < 0) return;
    if (_kern_ioctl( fd, WINE_INT3_MARK, NULL, 0 ) != 0) close( fd );  /* the kernel is not the one the add-on supports */
}
#endif

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"
#include "ddk/wdm.h"
#include "wine/list.h"
#include "wine/asm.h"
#include "unix_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(unwind);
WINE_DECLARE_DEBUG_CHANNEL(seh);

#include "dwarf.h"

static USHORT cs32_sel;  /* selector for %cs in 32-bit mode */
static USHORT cs64_sel;  /* selector for %cs in 64-bit mode */
static USHORT ds64_sel;  /* selector for %ds/%es/%ss in 64-bit mode */
static USHORT fs32_sel;  /* selector for %fs in 32-bit mode */

/***********************************************************************
 * signal context platform-specific definitions
 */
#ifdef linux

#include <asm/prctl.h>
static inline int arch_prctl( int func, void *ptr ) { return syscall( __NR_arch_prctl, func, ptr ); }

extern int alloc_fs_sel( int sel, void *base );
__ASM_GLOBAL_FUNC( alloc_fs_sel,
                   /* switch to 32-bit stack */
                   "pushq %rbx\n\t"
                   "pushq %r12\n\t"
                   "movq %rsp,%r12\n\t"
                   "movl 0x4(%rsi),%esp\n\t"  /* Tib.StackBase */
                   "subl $0x20,%esp\n\t"
                   /* setup modify_ldt struct on 32-bit stack */
                   "movl %edi,(%rsp)\n\t"     /* entry_number */
                   "movl %esi,4(%rsp)\n\t"    /* base */
                   "movl $~0,8(%rsp)\n\t"     /* limit */
                   "movl $0x41,12(%rsp)\n\t"  /* seg_32bit | usable */
                   /* invoke 32-bit syscall */
                   "movl %esp,%ebx\n\t"
                   "movl $0xf3,%eax\n\t"      /* SYS_set_thread_area */
                   "int $0x80\n\t"
                   /* restore stack */
                   "movl (%rsp),%eax\n\t"     /* entry_number */
                   "leal 0x3(,%eax,8),%eax\n\t"  /* make GDT selector */
                   "movq %r12,%rsp\n\t"
                   "popq %r12\n\t"
                   "popq %rbx\n\t"
                   "ret" );

struct modify_ldt_s
{
    unsigned int  entry_number;
    unsigned int  base_addr;
    unsigned int  limit;
    unsigned int  seg_32bit : 1;
    unsigned int  contents : 2;
    unsigned int  read_exec_only : 1;
    unsigned int  limit_in_pages : 1;
    unsigned int  seg_not_present : 1;
    unsigned int  usable : 1;
    unsigned int  garbage : 25;
};

extern int modify_ldt( struct modify_ldt_s *ldt );
__ASM_GLOBAL_FUNC( modify_ldt,
                   /* switch to 32-bit stack */
                   "pushq %rbx\n\t"
                   "pushq %r12\n\t"
                   "movq %rsp,%r12\n\t"
                   "movq %gs:0x30,%rax\n\t"
                   "leal 0x2000(%eax),%esp\n\t"  /* teb32 */
                   /* copy modify_ldt struct to 32-bit stack */
                   "pushq 8(%rdi)\n\t"
                   "pushq 0(%rdi)\n\t"
                   /* invoke 32-bit syscall */
                   "movl $0x7b,%eax\n\t"  /* SYS_modify_ldt */
                   "movl $0x11,%ebx\n\t"  /* func */
                   "movl %esp,%ecx\n\t"   /* ldt_ptr */
                   "movl $0x10,%edx\n\t"  /* sizeof(*ldt_ptr) */
                   "int $0x80\n\t"
                   /* restore stack */
                   "movq %r12,%rsp\n\t"
                   "popq %r12\n\t"
                   "popq %rbx\n\t"
                   "ret" );

#ifndef PR_SET_SYSCALL_USER_DISPATCH
#define PR_SET_SYSCALL_USER_DISPATCH 59
#define PR_SYS_DISPATCH_OFF          0
#define PR_SYS_DISPATCH_ON           1
#endif

#ifndef FP_XSTATE_MAGIC1
#define FP_XSTATE_MAGIC1 0x46505853
#endif

#define RAX_sig(context)     ((context)->uc_mcontext.gregs[REG_RAX])
#define RBX_sig(context)     ((context)->uc_mcontext.gregs[REG_RBX])
#define RCX_sig(context)     ((context)->uc_mcontext.gregs[REG_RCX])
#define RDX_sig(context)     ((context)->uc_mcontext.gregs[REG_RDX])
#define RSI_sig(context)     ((context)->uc_mcontext.gregs[REG_RSI])
#define RDI_sig(context)     ((context)->uc_mcontext.gregs[REG_RDI])
#define RBP_sig(context)     ((context)->uc_mcontext.gregs[REG_RBP])
#define R8_sig(context)      ((context)->uc_mcontext.gregs[REG_R8])
#define R9_sig(context)      ((context)->uc_mcontext.gregs[REG_R9])
#define R10_sig(context)     ((context)->uc_mcontext.gregs[REG_R10])
#define R11_sig(context)     ((context)->uc_mcontext.gregs[REG_R11])
#define R12_sig(context)     ((context)->uc_mcontext.gregs[REG_R12])
#define R13_sig(context)     ((context)->uc_mcontext.gregs[REG_R13])
#define R14_sig(context)     ((context)->uc_mcontext.gregs[REG_R14])
#define R15_sig(context)     ((context)->uc_mcontext.gregs[REG_R15])
#define CS_sig(context)      (*((WORD *)&(context)->uc_mcontext.gregs[REG_CSGSFS] + 0))
#define GS_sig(context)      (*((WORD *)&(context)->uc_mcontext.gregs[REG_CSGSFS] + 1))
#define FS_sig(context)      (*((WORD *)&(context)->uc_mcontext.gregs[REG_CSGSFS] + 2))
#define SS_sig(context)      (*((WORD *)&(context)->uc_mcontext.gregs[REG_CSGSFS] + 3))
#define RSP_sig(context)     ((context)->uc_mcontext.gregs[REG_RSP])
#define RIP_sig(context)     ((context)->uc_mcontext.gregs[REG_RIP])
#define EFL_sig(context)     ((context)->uc_mcontext.gregs[REG_EFL])
#define TRAP_sig(context)    ((context)->uc_mcontext.gregs[REG_TRAPNO])
#define ERROR_sig(context)   ((context)->uc_mcontext.gregs[REG_ERR])
#define FPU_sig(context)     ((void *)((context)->uc_mcontext.fpregs))
#define XState_sig(fpu)      (((unsigned int *)((XMM_SAVE_AREA32 *)fpu)->Reserved4)[12] == FP_XSTATE_MAGIC1 ? (XSAVE_AREA_HEADER *)(((XMM_SAVE_AREA32 *)fpu) + 1) : NULL)

#elif defined(__FreeBSD__) || defined (__FreeBSD_kernel__)

#include <machine/segments.h>
#include <machine/trap.h>

#define RAX_sig(context)     ((context)->uc_mcontext.mc_rax)
#define RBX_sig(context)     ((context)->uc_mcontext.mc_rbx)
#define RCX_sig(context)     ((context)->uc_mcontext.mc_rcx)
#define RDX_sig(context)     ((context)->uc_mcontext.mc_rdx)
#define RSI_sig(context)     ((context)->uc_mcontext.mc_rsi)
#define RDI_sig(context)     ((context)->uc_mcontext.mc_rdi)
#define RBP_sig(context)     ((context)->uc_mcontext.mc_rbp)
#define R8_sig(context)      ((context)->uc_mcontext.mc_r8)
#define R9_sig(context)      ((context)->uc_mcontext.mc_r9)
#define R10_sig(context)     ((context)->uc_mcontext.mc_r10)
#define R11_sig(context)     ((context)->uc_mcontext.mc_r11)
#define R12_sig(context)     ((context)->uc_mcontext.mc_r12)
#define R13_sig(context)     ((context)->uc_mcontext.mc_r13)
#define R14_sig(context)     ((context)->uc_mcontext.mc_r14)
#define R15_sig(context)     ((context)->uc_mcontext.mc_r15)
#define CS_sig(context)      ((context)->uc_mcontext.mc_cs)
#define DS_sig(context)      ((context)->uc_mcontext.mc_ds)
#define ES_sig(context)      ((context)->uc_mcontext.mc_es)
#define FS_sig(context)      ((context)->uc_mcontext.mc_fs)
#define GS_sig(context)      ((context)->uc_mcontext.mc_gs)
#define SS_sig(context)      ((context)->uc_mcontext.mc_ss)
#define EFL_sig(context)     ((context)->uc_mcontext.mc_rflags)
#define RIP_sig(context)     ((context)->uc_mcontext.mc_rip)
#define RSP_sig(context)     ((context)->uc_mcontext.mc_rsp)
#define TRAP_sig(context)    ((context)->uc_mcontext.mc_trapno)
#define ERROR_sig(context)   ((context)->uc_mcontext.mc_err)
#define FPU_sig(context)     ((void *)((context)->uc_mcontext.mc_fpstate))
#define XState_sig(context)  NULL

#elif defined(__NetBSD__)

#define RAX_sig(context)    ((context)->uc_mcontext.__gregs[_REG_RAX])
#define RBX_sig(context)    ((context)->uc_mcontext.__gregs[_REG_RBX])
#define RCX_sig(context)    ((context)->uc_mcontext.__gregs[_REG_RCX])
#define RDX_sig(context)    ((context)->uc_mcontext.__gregs[_REG_RDX])
#define RSI_sig(context)    ((context)->uc_mcontext.__gregs[_REG_RSI])
#define RDI_sig(context)    ((context)->uc_mcontext.__gregs[_REG_RDI])
#define RBP_sig(context)    ((context)->uc_mcontext.__gregs[_REG_RBP])
#define R8_sig(context)     ((context)->uc_mcontext.__gregs[_REG_R8])
#define R9_sig(context)     ((context)->uc_mcontext.__gregs[_REG_R9])
#define R10_sig(context)    ((context)->uc_mcontext.__gregs[_REG_R10])
#define R11_sig(context)    ((context)->uc_mcontext.__gregs[_REG_R11])
#define R12_sig(context)    ((context)->uc_mcontext.__gregs[_REG_R12])
#define R13_sig(context)    ((context)->uc_mcontext.__gregs[_REG_R13])
#define R14_sig(context)    ((context)->uc_mcontext.__gregs[_REG_R14])
#define R15_sig(context)    ((context)->uc_mcontext.__gregs[_REG_R15])
#define CS_sig(context)     ((context)->uc_mcontext.__gregs[_REG_CS])
#define DS_sig(context)     ((context)->uc_mcontext.__gregs[_REG_DS])
#define ES_sig(context)     ((context)->uc_mcontext.__gregs[_REG_ES])
#define FS_sig(context)     ((context)->uc_mcontext.__gregs[_REG_FS])
#define GS_sig(context)     ((context)->uc_mcontext.__gregs[_REG_GS])
#define SS_sig(context)     ((context)->uc_mcontext.__gregs[_REG_SS])
#define EFL_sig(context)    ((context)->uc_mcontext.__gregs[_REG_RFL])
#define RIP_sig(context)    (*((unsigned long*)&(context)->uc_mcontext.__gregs[_REG_RIP]))
#define RSP_sig(context)    (*((unsigned long*)&(context)->uc_mcontext.__gregs[_REG_URSP]))
#define TRAP_sig(context)   ((context)->uc_mcontext.__gregs[_REG_TRAPNO])
#define ERROR_sig(context)  ((context)->uc_mcontext.__gregs[_REG_ERR])
#define FPU_sig(context)    ((void *)((context)->uc_mcontext.__fpregs))
#define XState_sig(context) NULL

#elif defined (__APPLE__)

#include <i386/user_ldt.h>

/* The 'full' structs were added in the macOS 10.14.6 SDK/Xcode 10.3. */
#ifndef _STRUCT_X86_THREAD_FULL_STATE64
#define _STRUCT_X86_THREAD_FULL_STATE64 struct __darwin_x86_thread_full_state64
_STRUCT_X86_THREAD_FULL_STATE64
{
        _STRUCT_X86_THREAD_STATE64      __ss64;
        __uint64_t                      __ds;
        __uint64_t                      __es;
        __uint64_t                      __ss;
        __uint64_t                      __gsbase;
};
#endif

#ifndef _STRUCT_MCONTEXT64_FULL
#define _STRUCT_MCONTEXT64_FULL      struct __darwin_mcontext64_full
_STRUCT_MCONTEXT64_FULL
{
        _STRUCT_X86_EXCEPTION_STATE64   __es;
        _STRUCT_X86_THREAD_FULL_STATE64 __ss;
        _STRUCT_X86_FLOAT_STATE64       __fs;
};
#endif

#ifndef _STRUCT_MCONTEXT_AVX64_FULL
#define _STRUCT_MCONTEXT_AVX64_FULL  struct __darwin_mcontext_avx64_full
_STRUCT_MCONTEXT_AVX64_FULL
{
        _STRUCT_X86_EXCEPTION_STATE64   __es;
        _STRUCT_X86_THREAD_FULL_STATE64 __ss;
        _STRUCT_X86_AVX_STATE64         __fs;
};
#endif

/* AVX512 structs were added in the macOS 10.13 SDK/Xcode 9. */
#ifdef _STRUCT_MCONTEXT_AVX512_64_FULL
#define SIZEOF_STRUCT_MCONTEXT_AVX512_64_FULL sizeof(_STRUCT_MCONTEXT_AVX512_64_FULL)
#else
#define SIZEOF_STRUCT_MCONTEXT_AVX512_64_FULL 2664
#endif

#define RAX_sig(context)     ((context)->uc_mcontext->__ss.__rax)
#define RBX_sig(context)     ((context)->uc_mcontext->__ss.__rbx)
#define RCX_sig(context)     ((context)->uc_mcontext->__ss.__rcx)
#define RDX_sig(context)     ((context)->uc_mcontext->__ss.__rdx)
#define RSI_sig(context)     ((context)->uc_mcontext->__ss.__rsi)
#define RDI_sig(context)     ((context)->uc_mcontext->__ss.__rdi)
#define RBP_sig(context)     ((context)->uc_mcontext->__ss.__rbp)
#define R8_sig(context)      ((context)->uc_mcontext->__ss.__r8)
#define R9_sig(context)      ((context)->uc_mcontext->__ss.__r9)
#define R10_sig(context)     ((context)->uc_mcontext->__ss.__r10)
#define R11_sig(context)     ((context)->uc_mcontext->__ss.__r11)
#define R12_sig(context)     ((context)->uc_mcontext->__ss.__r12)
#define R13_sig(context)     ((context)->uc_mcontext->__ss.__r13)
#define R14_sig(context)     ((context)->uc_mcontext->__ss.__r14)
#define R15_sig(context)     ((context)->uc_mcontext->__ss.__r15)
#define CS_sig(context)      ((context)->uc_mcontext->__ss.__cs)
#define FS_sig(context)      ((context)->uc_mcontext->__ss.__fs)
#define GS_sig(context)      ((context)->uc_mcontext->__ss.__gs)
#define EFL_sig(context)     ((context)->uc_mcontext->__ss.__rflags)
#define RIP_sig(context)     ((context)->uc_mcontext->__ss.__rip)
#define RSP_sig(context)     ((context)->uc_mcontext->__ss.__rsp)
#define TRAP_sig(context)    ((context)->uc_mcontext->__es.__trapno)
#define ERROR_sig(context)   ((context)->uc_mcontext->__es.__err)

/* Once a custom LDT is installed (i.e. Wow64), mcontext will point to a
 * larger '_full' struct which includes DS, ES, SS, and GSbase.
 * This changes the offset of the FPU state.
 * Checking mcsize is the only way to determine which mcontext is in use.
 */
static inline void *FPU_sig( const ucontext_t *context )
{
    if (context->uc_mcsize == sizeof(_STRUCT_MCONTEXT64_FULL) ||
        context->uc_mcsize == sizeof(_STRUCT_MCONTEXT_AVX64_FULL) ||
        context->uc_mcsize == SIZEOF_STRUCT_MCONTEXT_AVX512_64_FULL)
    {
        return &((_STRUCT_MCONTEXT64_FULL *)context->uc_mcontext)->__fs.__fpu_fcw;
    }
    return &(context)->uc_mcontext->__fs.__fpu_fcw;
}

static inline const WORD *SS_sig_ptr( const ucontext_t *context )
{
    if (context->uc_mcsize == sizeof(_STRUCT_MCONTEXT64_FULL) ||
        context->uc_mcsize == sizeof(_STRUCT_MCONTEXT_AVX64_FULL) ||
        context->uc_mcsize == SIZEOF_STRUCT_MCONTEXT_AVX512_64_FULL)
    {
        return (WORD *)&((_STRUCT_MCONTEXT64_FULL *)context->uc_mcontext)->__ss.__ss;
    }
    return &ds64_sel;
}
#define SS_sig(context) (*SS_sig_ptr(context))

#define XState_sig(context)  NULL

#elif defined (__HAIKU__)

#define RAX_sig(context)     ((context)->uc_mcontext.rax)
#define RBX_sig(context)     ((context)->uc_mcontext.rbx)
#define RCX_sig(context)     ((context)->uc_mcontext.rcx)
#define RDX_sig(context)     ((context)->uc_mcontext.rdx)
#define RSI_sig(context)     ((context)->uc_mcontext.rsi)
#define RDI_sig(context)     ((context)->uc_mcontext.rdi)
#define RBP_sig(context)     ((context)->uc_mcontext.rbp)
#define R8_sig(context)      ((context)->uc_mcontext.r8)
#define R9_sig(context)      ((context)->uc_mcontext.r9)
#define R10_sig(context)     ((context)->uc_mcontext.r10)
#define R11_sig(context)     ((context)->uc_mcontext.r11)
#define R12_sig(context)     ((context)->uc_mcontext.r12)
#define R13_sig(context)     ((context)->uc_mcontext.r13)
#define R14_sig(context)     ((context)->uc_mcontext.r14)
#define R15_sig(context)     ((context)->uc_mcontext.r15)
/* the kernel records the code and stack segments of the interrupted code in the (otherwise unused) selector fields of the
 * saved FPU state, and puts back what is there when the handler returns */
#define CS_sig(context)      ((context)->uc_mcontext.fpu.fp_fxsave.cs)
#define FS_sig(context)      NULL
#define GS_sig(context)      NULL
#define SS_sig(context)      ((context)->uc_mcontext.fpu.fp_fxsave.ss)
#define EFL_sig(context)     ((context)->uc_mcontext.rflags)
#define RIP_sig(context)     ((context)->uc_mcontext.rip)
#define RSP_sig(context)     ((context)->uc_mcontext.rsp)
#define TRAP_sig(context)    TRAP_x86_PAGEFLT
#define ERROR_sig(context)   0
#define FPU_sig(context)     ((XMM_SAVE_AREA32 *)&(context)->uc_mcontext.fpu)
#define XState_sig(context)  NULL

#else
#error You must define the signal context functions for your platform
#endif

enum i386_trap_code
{
#if defined(__FreeBSD__) || defined (__FreeBSD_kernel__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__)
    TRAP_x86_DIVIDE     = T_DIVIDE,     /* Division by zero exception */
    TRAP_x86_TRCTRAP    = T_TRCTRAP,    /* Single-step exception */
    TRAP_x86_NMI        = T_NMI,        /* NMI interrupt */
    TRAP_x86_BPTFLT     = T_BPTFLT,     /* Breakpoint exception */
    TRAP_x86_OFLOW      = T_OFLOW,      /* Overflow exception */
    TRAP_x86_BOUND      = T_BOUND,      /* Bound range exception */
    TRAP_x86_PRIVINFLT  = T_PRIVINFLT,  /* Invalid opcode exception */
    TRAP_x86_DNA        = T_DNA,        /* Device not available exception */
    TRAP_x86_DOUBLEFLT  = T_DOUBLEFLT,  /* Double fault exception */
    TRAP_x86_FPOPFLT    = T_FPOPFLT,    /* Coprocessor segment overrun */
    TRAP_x86_TSSFLT     = T_TSSFLT,     /* Invalid TSS exception */
    TRAP_x86_SEGNPFLT   = T_SEGNPFLT,   /* Segment not present exception */
    TRAP_x86_STKFLT     = T_STKFLT,     /* Stack fault */
    TRAP_x86_PROTFLT    = T_PROTFLT,    /* General protection fault */
    TRAP_x86_PAGEFLT    = T_PAGEFLT,    /* Page fault */
    TRAP_x86_ARITHTRAP  = T_ARITHTRAP,  /* Floating point exception */
    TRAP_x86_ALIGNFLT   = T_ALIGNFLT,   /* Alignment check exception */
    TRAP_x86_MCHK       = T_MCHK,       /* Machine check exception */
    TRAP_x86_CACHEFLT   = T_XMMFLT      /* Cache flush exception */
#else
    TRAP_x86_DIVIDE     = 0,   /* Division by zero exception */
    TRAP_x86_TRCTRAP    = 1,   /* Single-step exception */
    TRAP_x86_NMI        = 2,   /* NMI interrupt */
    TRAP_x86_BPTFLT     = 3,   /* Breakpoint exception */
    TRAP_x86_OFLOW      = 4,   /* Overflow exception */
    TRAP_x86_BOUND      = 5,   /* Bound range exception */
    TRAP_x86_PRIVINFLT  = 6,   /* Invalid opcode exception */
    TRAP_x86_DNA        = 7,   /* Device not available exception */
    TRAP_x86_DOUBLEFLT  = 8,   /* Double fault exception */
    TRAP_x86_FPOPFLT    = 9,   /* Coprocessor segment overrun */
    TRAP_x86_TSSFLT     = 10,  /* Invalid TSS exception */
    TRAP_x86_SEGNPFLT   = 11,  /* Segment not present exception */
    TRAP_x86_STKFLT     = 12,  /* Stack fault */
    TRAP_x86_PROTFLT    = 13,  /* General protection fault */
    TRAP_x86_PAGEFLT    = 14,  /* Page fault */
    TRAP_x86_ARITHTRAP  = 16,  /* Floating point exception */
    TRAP_x86_ALIGNFLT   = 17,  /* Alignment check exception */
    TRAP_x86_MCHK       = 18,  /* Machine check exception */
    TRAP_x86_CACHEFLT   = 19   /* Cache flush exception */
#endif
};

struct machine_frame
{
    ULONG64 rip;
    ULONG64 cs;
    ULONG64 eflags;
    ULONG64 rsp;
    ULONG64 ss;
};

/* stack layout when calling KiUserExceptionDispatcher */
struct exc_stack_layout
{
    CONTEXT              context;        /* 000 */
    CONTEXT_EX           context_ex;     /* 4d0 */
    EXCEPTION_RECORD     rec;            /* 4f0 */
    ULONG64              align;          /* 588 */
    struct machine_frame machine_frame;  /* 590 */
    ULONG64              align2;         /* 5b8 */
};
C_ASSERT( offsetof(struct exc_stack_layout, rec) == 0x4f0 );
C_ASSERT( offsetof(struct exc_stack_layout, machine_frame) == 0x590 );
C_ASSERT( sizeof(struct exc_stack_layout) == 0x5c0 );

/* stack layout when calling KiUserApcDispatcher */
struct apc_stack_layout
{
    CONTEXT              context;        /* 000 */
    CONTEXT_EX           context_ex;     /* 4d0 */
    KCONTINUE_ARGUMENT   continue_arg;   /* 4f0 */
    ULONG64              align1;         /* 508 */
    APC_CALLBACK_DATA    callback_data;  /* 510 */
    struct machine_frame machine_frame;  /* 530 */
    ULONG64              align2;         /* 558 */
};
C_ASSERT( offsetof(struct apc_stack_layout, continue_arg) == 0x4f0 );
C_ASSERT( offsetof(struct apc_stack_layout, machine_frame) == 0x530 );
C_ASSERT( sizeof(struct apc_stack_layout) == 0x560 );

/* stack layout when calling KiUserCallbackDispatcher */
struct callback_stack_layout
{
    ULONG64              padding[4];     /* 000 parameter space for called function */
    void                *args;           /* 020 arguments */
    ULONG                len;            /* 028 arguments len */
    ULONG                id;             /* 02c function id */
    struct machine_frame machine_frame;  /* 030 machine frame */
    BYTE                 args_data[0];   /* 058 copied argument data */
};
C_ASSERT( offsetof(struct callback_stack_layout, machine_frame) == 0x30 );
C_ASSERT( sizeof(struct callback_stack_layout) == 0x58 );

#define RESTORE_FLAGS_INSTRUMENTATION          0x00010000
#define RESTORE_FLAGS_INCOMPLETE_FRAME_CONTEXT 0x00020000

struct syscall_frame
{
    ULONG64               rax;           /* 0000 */
    ULONG64               rbx;           /* 0008 */
    ULONG64               rcx;           /* 0010 */
    ULONG64               rdx;           /* 0018 */
    ULONG64               rsi;           /* 0020 */
    ULONG64               rdi;           /* 0028 */
    ULONG64               r8;            /* 0030 */
    ULONG64               r9;            /* 0038 */
    ULONG64               r10;           /* 0040 */
    ULONG64               r11;           /* 0048 */
    ULONG64               r12;           /* 0050 */
    ULONG64               r13;           /* 0058 */
    ULONG64               r14;           /* 0060 */
    ULONG64               r15;           /* 0068 */
    ULONG64               rip;           /* 0070 */
    ULONG64               cs;            /* 0078 */
    ULONG64               eflags;        /* 0080 */
    ULONG64               rsp;           /* 0088 */
    ULONG64               ss;            /* 0090 */
    ULONG64               rbp;           /* 0098 */
    struct syscall_frame *prev_frame;    /* 00a0 */
    void                 *syscall_cfa;   /* 00a8 */
    DWORD                 syscall_id;    /* 00b0 */
    DWORD                 restore_flags; /* 00b4 */
    DWORD                 align[2];      /* 00b8 */
    XSAVE_FORMAT          xsave;         /* 00c0 */
    DECLSPEC_ALIGN(64) XSAVE_AREA_HEADER xstate;    /* 02c0 */
};

C_ASSERT( offsetof( struct syscall_frame, xsave ) == 0xc0 );
C_ASSERT( offsetof( struct syscall_frame, xstate ) == 0x2c0 );
C_ASSERT( sizeof( struct syscall_frame ) == 0x300);

struct amd64_thread_data
{
    DWORD_PTR             dr0;           /* 02f0 debug registers */
    DWORD_PTR             dr1;           /* 02f8 */
    DWORD_PTR             dr2;           /* 0300 */
    DWORD_PTR             dr3;           /* 0308 */
    DWORD_PTR             dr6;           /* 0310 */
    DWORD_PTR             dr7;           /* 0318 */
    void                 *pthread_teb;   /* 0320 thread data for pthread */
    DWORD_PTR             frame_size;    /* 0328 syscall frame size including xstate */
    void                **instrumentation_callback; /* 0330 */
    DWORD                 fs;            /* 0338 WOW TEB selector */
    DWORD                 mxcsr;         /* 033c Unix-side mxcsr register */
    char                  syscall_dispatch; /* 0340 */
    void                 *wow_fs_base;   /* 0348 Haiku: base of the WOW TEB, or NULL if %fs is not switched */
};

C_ASSERT( sizeof(struct amd64_thread_data) <= sizeof(((struct teb_data *)0)->cpu_data) );
C_ASSERT( offsetof( TEB, GdiTebBatch ) + offsetof( struct amd64_thread_data, pthread_teb ) == 0x320 );
C_ASSERT( offsetof( TEB, GdiTebBatch ) + offsetof( struct amd64_thread_data, frame_size ) == 0x328 );
C_ASSERT( offsetof( TEB, GdiTebBatch ) + offsetof( struct amd64_thread_data, instrumentation_callback ) == 0x330 );
C_ASSERT( offsetof( TEB, GdiTebBatch ) + offsetof( struct amd64_thread_data, fs ) == 0x338 );
C_ASSERT( offsetof( TEB, GdiTebBatch ) + offsetof( struct amd64_thread_data, mxcsr ) == 0x33c );
C_ASSERT( offsetof( TEB, GdiTebBatch ) + offsetof( struct amd64_thread_data, syscall_dispatch ) == 0x340 );
C_ASSERT( offsetof( TEB, GdiTebBatch ) + offsetof( struct amd64_thread_data, wow_fs_base ) == 0x348 );

static inline struct amd64_thread_data *amd64_thread_data( struct thread_data *data )
{
    if (!data->teb) return NULL;
    return (struct amd64_thread_data *)get_teb_data( data )->cpu_data;
}

static unsigned int frame_size;
static unsigned int xstate_size = sizeof(XSAVE_AREA_HEADER);
static UINT64 xstate_extended_features;
static LONG syscall_dispatch_enabled = TRUE;

static inline struct thread_data *get_current_thread_data(void)
{
    unsigned long rsp;
    __asm__( "movq %%rsp,%0" : "=r" (rsp) );
    return (struct thread_data *)(rsp & ~signal_stack_mask);
}

extern void __wine_syscall_dispatcher_instrumentation(void);
static void *instrumentation_callback;
static pthread_mutex_t instrumentation_callback_mutex = PTHREAD_MUTEX_INITIALIZER;

void set_process_instrumentation_callback( void *callback )
{
    void *ptr = (char *)user_shared_data + page_size;
    sigset_t sigset;
    void *old;

    server_enter_uninterrupted_section( &instrumentation_callback_mutex, &sigset );
    old = InterlockedExchangePointer( &instrumentation_callback, callback );
    if (!old && callback)      InterlockedExchangePointer( ptr, __wine_syscall_dispatcher_instrumentation );
    else if (old && !callback) InterlockedExchangePointer( ptr, __wine_syscall_dispatcher );
    server_leave_uninterrupted_section( &instrumentation_callback_mutex, &sigset );
}

struct xcontext
{
    CONTEXT c;
    CONTEXT_EX c_ex;
};

static inline XSAVE_AREA_HEADER *xstate_from_context( const CONTEXT *context )
{
    CONTEXT_EX *xctx = (CONTEXT_EX *)(context + 1);

    if ((context->ContextFlags & CONTEXT_XSTATE) != CONTEXT_XSTATE) return NULL;
    return (XSAVE_AREA_HEADER *)((char *)xctx + xctx->XState.Offset);
}

static inline void context_init_xstate( CONTEXT *context, void *xstate_buffer )
{
    CONTEXT_EX *xctx;

    xctx = (CONTEXT_EX *)(context + 1);
    xctx->Legacy.Length = sizeof(CONTEXT);
    xctx->Legacy.Offset = -(LONG)sizeof(CONTEXT);

    if (xstate_buffer)
    {
        xctx->XState.Length = xstate_size;
        xctx->XState.Offset = (BYTE *)xstate_buffer - (BYTE *)xctx;
        context->ContextFlags |= CONTEXT_XSTATE;

        xctx->All.Length = sizeof(CONTEXT) + xctx->XState.Offset + xctx->XState.Length;
    }
    else
    {
        xctx->XState.Length = 25;
        xctx->XState.Offset = 0;

        xctx->All.Length = sizeof(CONTEXT) + 24; /* sizeof(CONTEXT_EX) minus 8 alignment bytes on x64. */
    }

    xctx->All.Offset = -(LONG)sizeof(CONTEXT);
}


/***********************************************************************
 *           dwarf_virtual_unwind
 *
 * Equivalent of RtlVirtualUnwind for builtin modules.
 */
static NTSTATUS dwarf_virtual_unwind( ULONG64 ip, ULONG64 *frame,CONTEXT *context,
                                      const struct dwarf_fde *fde, const struct dwarf_eh_bases *bases,
                                      PEXCEPTION_ROUTINE *handler, void **handler_data )
{
    const struct dwarf_cie *cie;
    const unsigned char *ptr, *augmentation, *end;
    ULONG_PTR len, code_end;
    struct frame_info info;
    struct frame_state state_stack[MAX_SAVED_STATES];
    int aug_z_format = 0;
    unsigned char lsda_encoding = DW_EH_PE_omit;

    memset( &info, 0, sizeof(info) );
    info.state_stack = state_stack;
    info.ip = (ULONG_PTR)bases->func;
    *handler = NULL;

    cie = (const struct dwarf_cie *)((const char *)&fde->cie_offset - fde->cie_offset);

    /* parse the CIE first */

    if (cie->version != 1 && cie->version != 3)
    {
        FIXME( "unknown CIE version %u at %p\n", cie->version, cie );
        return STATUS_INVALID_DISPOSITION;
    }
    ptr = cie->augmentation + strlen((const char *)cie->augmentation) + 1;

    info.code_align = dwarf_get_uleb128( &ptr );
    info.data_align = dwarf_get_sleb128( &ptr );
    if (cie->version == 1)
        info.retaddr_reg = *ptr++;
    else
        info.retaddr_reg = dwarf_get_uleb128( &ptr );
    info.state.cfa_rule = RULE_CFA_OFFSET;

    TRACE( "function %lx base %p cie %p len %x id %x version %x aug '%s' code_align %lu data_align %ld retaddr %s\n",
           ip, bases->func, cie, cie->length, cie->id, cie->version, cie->augmentation,
           info.code_align, info.data_align, dwarf_reg_names[info.retaddr_reg] );

    end = NULL;
    for (augmentation = cie->augmentation; *augmentation; augmentation++)
    {
        switch (*augmentation)
        {
        case 'z':
            len = dwarf_get_uleb128( &ptr );
            end = ptr + len;
            aug_z_format = 1;
            continue;
        case 'L':
            lsda_encoding = *ptr++;
            continue;
        case 'P':
        {
            unsigned char encoding = *ptr++;
            *handler = (void *)dwarf_get_ptr( &ptr, encoding, bases );
            continue;
        }
        case 'R':
            info.fde_encoding = *ptr++;
            continue;
        case 'S':
            info.signal_frame = 1;
            continue;
        }
        FIXME( "unknown augmentation '%c'\n", *augmentation );
        if (!end) return STATUS_INVALID_DISPOSITION;  /* cannot continue */
        break;
    }
    if (end) ptr = end;

    end = (const unsigned char *)(&cie->length + 1) + cie->length;
    execute_cfa_instructions( ptr, end, ip, &info, bases );

    ptr = (const unsigned char *)(fde + 1);
    info.ip = dwarf_get_ptr( &ptr, info.fde_encoding, bases );  /* fde code start */
    code_end = info.ip + dwarf_get_ptr( &ptr, info.fde_encoding & 0x0f, bases );  /* fde code length */

    if (aug_z_format)  /* get length of augmentation data */
    {
        len = dwarf_get_uleb128( &ptr );
        end = ptr + len;
    }
    else end = NULL;

    *handler_data = (void *)dwarf_get_ptr( &ptr, lsda_encoding, bases );
    if (end) ptr = end;

    end = (const unsigned char *)(&fde->length + 1) + fde->length;
    TRACE( "fde %p len %x personality %p lsda %p code %lx-%lx\n",
           fde, fde->length, *handler, *handler_data, info.ip, code_end );
    execute_cfa_instructions( ptr, end, ip, &info, bases );
    *frame = context->Rsp;
    apply_frame_state( context, &info.state, bases );

    TRACE( "next function rip=%016lx\n", context->Rip );
    TRACE( "  rax=%016lx rbx=%016lx rcx=%016lx rdx=%016lx\n",
           context->Rax, context->Rbx, context->Rcx, context->Rdx );
    TRACE( "  rsi=%016lx rdi=%016lx rbp=%016lx rsp=%016lx\n",
           context->Rsi, context->Rdi, context->Rbp, context->Rsp );
    TRACE( "   r8=%016lx  r9=%016lx r10=%016lx r11=%016lx\n",
           context->R8, context->R9, context->R10, context->R11 );
    TRACE( "  r12=%016lx r13=%016lx r14=%016lx r15=%016lx\n",
           context->R12, context->R13, context->R14, context->R15 );

    return STATUS_SUCCESS;
}


/***********************************************************************
 *           unwind_builtin_dll
 */
NTSTATUS unwind_builtin_dll( void *args )
{
    struct unwind_builtin_dll_params *params = args;
    DISPATCHER_CONTEXT *dispatch = params->dispatch;
    CONTEXT *context = params->context;
    struct dwarf_eh_bases bases;
    const struct dwarf_fde *fde = _Unwind_Find_FDE( (void *)(context->Rip - 1), &bases );

    if (fde)
        return dwarf_virtual_unwind( context->Rip, &dispatch->EstablisherFrame, context, fde,
                                     &bases, &dispatch->LanguageHandler, &dispatch->HandlerData );
    return STATUS_UNSUCCESSFUL;
}


static inline void set_sigcontext( const CONTEXT *context, ucontext_t *sigcontext )
{
    RAX_sig(sigcontext) = context->Rax;
    RCX_sig(sigcontext) = context->Rcx;
    RDX_sig(sigcontext) = context->Rdx;
    RBX_sig(sigcontext) = context->Rbx;
    RSP_sig(sigcontext) = context->Rsp;
    RBP_sig(sigcontext) = context->Rbp;
    RSI_sig(sigcontext) = context->Rsi;
    RDI_sig(sigcontext) = context->Rdi;
    R8_sig(sigcontext)  = context->R8;
    R9_sig(sigcontext)  = context->R9;
    R10_sig(sigcontext) = context->R10;
    R11_sig(sigcontext) = context->R11;
    R12_sig(sigcontext) = context->R12;
    R13_sig(sigcontext) = context->R13;
    R14_sig(sigcontext) = context->R14;
    R15_sig(sigcontext) = context->R15;
    RIP_sig(sigcontext) = context->Rip;
#ifndef __HAIKU__
    CS_sig(sigcontext)  = context->SegCs;
    FS_sig(sigcontext)  = context->SegFs;
    EFL_sig(sigcontext) = context->EFlags;
#else
    CS_sig(sigcontext)  = context->SegCs;
    SS_sig(sigcontext)  = context->SegSs;
#endif
}


static inline BOOL is_16bit( const ucontext_t *sigcontext )
{
#ifdef __HAIKU__
    /* Haiku's user stack segment selector is not the one Wine reads from %ds at start-up, so every fault looked like one in
     * 16-bit code: setup_raise_exception() then took the stack pointer from a WoW TEB that does not exist, faulted again
     * inside the signal handler with SIGSEGV blocked, and the thread spun in that fault for ever (and could not be killed). */
    return FALSE;
#else
    return SS_sig(sigcontext) != ds64_sel;
#endif
}


extern void clear_alignment_flag(void);
__ASM_GLOBAL_FUNC( clear_alignment_flag,
                   "pushfq\n\t"
                   __ASM_CFI(".cfi_adjust_cfa_offset 8\n\t")
                   "andl $~0x40000,(%rsp)\n\t"
                   "popfq\n\t"
                   __ASM_CFI(".cfi_adjust_cfa_offset -8\n\t")
                   "ret" )


/***********************************************************************
 *           init_handler
 */
static inline struct thread_data *init_handler( void *sigcontext )
{
    struct thread_data *data = get_current_thread_data();
    struct amd64_thread_data *amd64_data;

    clear_alignment_flag();
    if (!(amd64_data = amd64_thread_data( data ))) return data;

#ifdef __linux__
    amd64_data->syscall_dispatch = 0; /* SYSCALL_DISPATCH_FILTER_ALLOW */
    if (fs32_sel) arch_prctl( ARCH_SET_FS, amd64_data->pthread_teb );
#elif defined __HAIKU__
    if (amd64_data->pthread_teb) haiku_set_fs_base( amd64_data->pthread_teb );
#elif defined __APPLE__
    _thread_set_tsd_base( (uint64_t)amd64_data->pthread_teb );

    /* When in a syscall, CS will be the kernel's selector (0x07, SYSCALL_CS in xnu source)
     * instead of the user selector (cs64_sel: 0x2b, USER64_CS).
     * Fix up sigcontext so later code can compare it to cs64_sel.
     *
     * Only applies on Intel, not under Rosetta.
     */
    if (CS_sig((ucontext_t *)sigcontext) == 0x07 /* SYSCALL_CS */)
        CS_sig((ucontext_t *)sigcontext) = cs64_sel;
#endif
    return data;
}


/***********************************************************************
 *           leave_handler
 */
static inline void leave_handler( struct thread_data *data, ucontext_t *sigcontext )
{
    struct amd64_thread_data *amd64_data = amd64_thread_data( data );

    if (!amd64_data) return;
#ifdef __linux__
    if (!is_inside_signal_stack( data, (void *)RSP_sig(sigcontext )) &&
        !is_inside_syscall( data, RSP_sig(sigcontext) ))
    {
        amd64_data->syscall_dispatch = 1;  /* SYSCALL_DISPATCH_FILTER_BLOCK */
        if (fs32_sel) __asm__ volatile( "movw %0,%%fs" :: "r" (fs32_sel) );
    }
#elif defined __HAIKU__
    if (amd64_data->wow_fs_base &&
        !is_inside_signal_stack( data, (void *)RSP_sig(sigcontext )) &&
        !is_inside_syscall( data, RSP_sig(sigcontext) ))
        haiku_set_fs_base( amd64_data->wow_fs_base );
#elif defined __APPLE__
    if (!is_inside_signal_stack( data, (void *)RSP_sig(sigcontext )) &&
        !is_inside_syscall( data, RSP_sig(sigcontext )))
        _thread_set_tsd_base( (uint64_t)data->teb );
#endif
    if (is_16bit( sigcontext )) return;
#ifdef DS_sig
    DS_sig(sigcontext) = ds64_sel;
#else
    __asm__ volatile( "movw %0,%%ds" :: "r" (ds64_sel) );
#endif
#ifdef ES_sig
    ES_sig(sigcontext) = ds64_sel;
#else
    __asm__ volatile( "movw %0,%%es" :: "r" (ds64_sel) );
#endif
}


/***********************************************************************
 *           save_context
 *
 * Set the register values from a sigcontext.
 */
static void save_context( struct thread_data *data, struct xcontext *xcontext,
                          const ucontext_t *sigcontext )
{
    CONTEXT *context = &xcontext->c;
    struct amd64_thread_data *amd64_data = amd64_thread_data( data );

    context->ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER | CONTEXT_SEGMENTS | CONTEXT_DEBUG_REGISTERS;
    context->Rax    = RAX_sig(sigcontext);
    context->Rcx    = RCX_sig(sigcontext);
    context->Rdx    = RDX_sig(sigcontext);
    context->Rbx    = RBX_sig(sigcontext);
    context->Rsp    = RSP_sig(sigcontext);
    context->Rbp    = RBP_sig(sigcontext);
    context->Rsi    = RSI_sig(sigcontext);
    context->Rdi    = RDI_sig(sigcontext);
    context->R8     = R8_sig(sigcontext);
    context->R9     = R9_sig(sigcontext);
    context->R10    = R10_sig(sigcontext);
    context->R11    = R11_sig(sigcontext);
    context->R12    = R12_sig(sigcontext);
    context->R13    = R13_sig(sigcontext);
    context->R14    = R14_sig(sigcontext);
    context->R15    = R15_sig(sigcontext);
    context->Rip    = RIP_sig(sigcontext);
#ifndef __HAIKU__
    context->SegCs  = CS_sig(sigcontext);
    context->SegFs  = FS_sig(sigcontext);
    context->EFlags = EFL_sig(sigcontext);
#else
    context->SegCs  = CS_sig(sigcontext);
    context->SegFs  = amd64_thread_data( data )->fs;  /* 0 unless the kernel's LDT support is used */
    /* the flags are not written back (see set_sigcontext), but wow64cpu pops them from the 32-bit context into an iretq: left
     * as the stack happened to be they sometimes had NT set, the iretq faulted and each fault nested one more exception on the
     * 64-bit stack until the thread died of "stack overflow" (an exception in 32-bit code every few thousand times) */
    context->EFlags = EFL_sig(sigcontext);
#endif
    context->SegDs  = ds64_sel;
    context->SegEs  = ds64_sel;
    context->SegGs  = ds64_sel;
    context->SegSs  = ds64_sel;
    if (amd64_data)
    {
        context->Dr0 = amd64_data->dr0;
        context->Dr1 = amd64_data->dr1;
        context->Dr2 = amd64_data->dr2;
        context->Dr3 = amd64_data->dr3;
        context->Dr6 = amd64_data->dr6;
        context->Dr7 = amd64_data->dr7;
    }
    else context->Dr7 = 0;

    if (FPU_sig(sigcontext))
    {
        XSAVE_AREA_HEADER *xs;

        context->ContextFlags |= CONTEXT_FLOATING_POINT;
        memcpy( &context->FltSave, FPU_sig(sigcontext), sizeof(context->FltSave) );
        context->MxCsr = context->FltSave.MxCsr;
        if (xstate_extended_features && (xs = XState_sig(FPU_sig(sigcontext))))
        {
            /* xcontext and sigcontext are both on the signal stack, so we can
             * just reference sigcontext without overflowing 32 bit XState.Offset */
            context_init_xstate( context, xs );
            assert( xcontext->c_ex.XState.Offset == (BYTE *)xs - (BYTE *)&xcontext->c_ex );
        }
    }
    if (is_16bit( sigcontext ))  /* get the actual selector values */
    {
        context->SegSs = SS_sig(sigcontext);
#ifdef DS_sig
        context->SegDs = DS_sig(sigcontext);
#else
        __asm__( "movw %%ds,%0" : "=r" (context->SegDs) );
#endif
#ifdef ES_sig
        context->SegEs = ES_sig(sigcontext);
#else
        __asm__( "movw %%es,%0" : "=r" (context->SegEs) );
#endif
    }
}


/***********************************************************************
 *           fixup_frame_fpu_state
 *
 * Set FP frame state not saved in __wine_unix_call_dispatcher from sigcontext.
 */
static void fixup_frame_fpu_state( struct syscall_frame *frame, const ucontext_t *sigcontext )
{
    XSAVE_FORMAT xsave;

    memset( &frame->xstate, 0, sizeof(frame->xstate) );
    if (user_shared_data->XState.CompactionEnabled)
        frame->xstate.CompactionMask = 0x8000000000000000 | user_shared_data->XState.EnabledFeatures;

    if (!FPU_sig(sigcontext)) return;
    memcpy( &xsave, FPU_sig(sigcontext), sizeof(xsave) );
    memcpy( &xsave.XmmRegisters[6], &frame->xsave.XmmRegisters[6], 10 * sizeof(*xsave.XmmRegisters) );
    xsave.MxCsr = frame->xsave.MxCsr;
    frame->xsave = xsave;
    frame->xstate.Mask = XSTATE_MASK_LEGACY;
}


/***********************************************************************
 *           restore_context
 *
 * Build a sigcontext from the register values.
 */
static void restore_context( struct thread_data *data, const struct xcontext *xcontext,
                             ucontext_t *sigcontext )
{
    const CONTEXT *context = &xcontext->c;
    struct amd64_thread_data *amd64_data = amd64_thread_data( data );

    if (amd64_data)
    {
        amd64_data->dr0 = context->Dr0;
        amd64_data->dr1 = context->Dr1;
        amd64_data->dr2 = context->Dr2;
        amd64_data->dr3 = context->Dr3;
        amd64_data->dr6 = context->Dr6;
        amd64_data->dr7 = context->Dr7;
    }
    set_sigcontext( context, sigcontext );
    if (FPU_sig(sigcontext)) memcpy( FPU_sig(sigcontext), &context->FltSave, sizeof(context->FltSave) );
    leave_handler( data, sigcontext );
}


/***********************************************************************
 *           signal_set_full_context
 */
NTSTATUS signal_set_full_context( CONTEXT *context )
{
    NTSTATUS status = NtSetContextThread( GetCurrentThread(), context );

    if (!status && (context->ContextFlags & CONTEXT_INTEGER) == CONTEXT_INTEGER)
        get_syscall_frame(get_thread_data())->restore_flags |= CONTEXT_INTEGER;
    return status;
}


/***********************************************************************
 *              get_native_context
 */
void *get_native_context( CONTEXT *context )
{
    return context;
}


/***********************************************************************
 *              get_wow_context
 */
void *get_wow_context( CONTEXT *context )
{
    if (context->SegCs != cs64_sel) return NULL;
    return get_cpu_area( get_thread_data(), IMAGE_FILE_MACHINE_I386 );
}


/***********************************************************************
 *              NtSetContextThread  (NTDLL.@)
 *              ZwSetContextThread  (NTDLL.@)
 */
NTSTATUS WINAPI NtSetContextThread( HANDLE handle, const CONTEXT *context )
{
    NTSTATUS ret = STATUS_SUCCESS;
    DWORD flags = context->ContextFlags & ~CONTEXT_AMD64;
    BOOL self = (handle == GetCurrentThread());
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    struct amd64_thread_data *amd64_data = amd64_thread_data( data );

    if (self && !frame) return STATUS_ACCESS_DENIED;

    if ((flags & CONTEXT_XSTATE) && xstate_extended_features)
    {
        CONTEXT_EX *context_ex = (CONTEXT_EX *)(context + 1);
        XSAVE_AREA_HEADER *xs = (XSAVE_AREA_HEADER *)((char *)context_ex + context_ex->XState.Offset);

        if (context_ex->XState.Length < sizeof(XSAVE_AREA_HEADER) ||
            context_ex->XState.Length > xstate_size)
            return STATUS_INVALID_PARAMETER;
        if ((xs->Mask & xstate_extended_features)
            && (context_ex->XState.Length < xstate_get_size( xs->CompactionMask, xs->Mask )))
            return STATUS_BUFFER_OVERFLOW;
    }
    else flags &= ~CONTEXT_XSTATE;

    /* debug registers require a server call */
    if (self && (flags & CONTEXT_DEBUG_REGISTERS))
        self = (amd64_data->dr0 == context->Dr0 &&
                amd64_data->dr1 == context->Dr1 &&
                amd64_data->dr2 == context->Dr2 &&
                amd64_data->dr3 == context->Dr3 &&
                amd64_data->dr6 == context->Dr6 &&
                amd64_data->dr7 == context->Dr7);

    if (!self)
    {
        ret = set_thread_context( handle, context, &self, IMAGE_FILE_MACHINE_AMD64 );
#ifdef __APPLE__
        if ((flags & CONTEXT_DEBUG_REGISTERS) && (ret == STATUS_UNSUCCESSFUL))
            WARN_(seh)( "Setting debug registers is not supported under Rosetta\n" );
#endif
        if (ret || !self) return ret;
        if (flags & CONTEXT_DEBUG_REGISTERS)
        {
            amd64_data->dr0 = context->Dr0;
            amd64_data->dr1 = context->Dr1;
            amd64_data->dr2 = context->Dr2;
            amd64_data->dr3 = context->Dr3;
            amd64_data->dr6 = context->Dr6;
            amd64_data->dr7 = context->Dr7;
        }
    }

    if (flags & CONTEXT_INTEGER)
    {
        frame->rax = context->Rax;
        frame->rbx = context->Rbx;
        frame->rcx = context->Rcx;
        frame->rdx = context->Rdx;
        frame->rbp = context->Rbp;
        frame->rsi = context->Rsi;
        frame->rdi = context->Rdi;
        frame->r8  = context->R8;
        frame->r9  = context->R9;
        frame->r10 = context->R10;
        frame->r11 = context->R11;
        frame->r12 = context->R12;
        frame->r13 = context->R13;
        frame->r14 = context->R14;
        frame->r15 = context->R15;
    }
    if (flags & CONTEXT_CONTROL)
    {
        frame->rsp    = context->Rsp;
        frame->rip    = context->Rip;
        frame->eflags = context->EFlags;
    }
    if (flags & CONTEXT_FLOATING_POINT)
    {
        frame->xsave = context->FltSave;
        frame->xsave.MxCsr = context->MxCsr;
        frame->xstate.Mask |= XSTATE_MASK_LEGACY;
    }
    if (flags & CONTEXT_XSTATE)
    {
        CONTEXT_EX *context_ex = (CONTEXT_EX *)(context + 1);
        XSAVE_AREA_HEADER *xs = (XSAVE_AREA_HEADER *)((char *)context_ex + context_ex->XState.Offset);
        UINT64 mask = frame->xstate.Mask;

        if (user_shared_data->XState.CompactionEnabled)
            frame->xstate.CompactionMask |= xstate_extended_features;
        copy_xstate( &frame->xstate, xs, xs->Mask );
        if (xs->CompactionMask) frame->xstate.Mask |= mask & ~xs->CompactionMask;
    }

    frame->restore_flags |= flags & ~CONTEXT_INTEGER;
    return STATUS_SUCCESS;
}


/***********************************************************************
 *              NtGetContextThread  (NTDLL.@)
 *              ZwGetContextThread  (NTDLL.@)
 */
NTSTATUS WINAPI NtGetContextThread( HANDLE handle, CONTEXT *context )
{
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    struct amd64_thread_data *amd64_data = amd64_thread_data( data );
    DWORD needed_flags = context->ContextFlags & ~CONTEXT_AMD64;
    BOOL self = (handle == GetCurrentThread());

    if (self && !frame) return STATUS_ACCESS_DENIED;

    /* debug registers require a server call */
    if (needed_flags & CONTEXT_DEBUG_REGISTERS) self = FALSE;

    if (!self)
    {
        NTSTATUS ret = get_thread_context( handle, context, &self, IMAGE_FILE_MACHINE_AMD64 );
        if (ret || !self) return ret;
    }

    if (needed_flags & CONTEXT_INTEGER)
    {
        context->Rax = frame->rax;
        context->Rbx = frame->rbx;
        context->Rcx = frame->rcx;
        context->Rdx = frame->rdx;
        context->Rbp = frame->rbp;
        context->Rsi = frame->rsi;
        context->Rdi = frame->rdi;
        context->R8  = frame->r8;
        context->R9  = frame->r9;
        context->R10 = frame->r10;
        context->R11 = frame->r11;
        context->R12 = frame->r12;
        context->R13 = frame->r13;
        context->R14 = frame->r14;
        context->R15 = frame->r15;
        context->ContextFlags |= CONTEXT_INTEGER;
    }
    if (needed_flags & CONTEXT_CONTROL)
    {
        context->Rsp    = frame->rsp;
        context->Rip    = frame->rip;
        context->EFlags = frame->eflags;
        context->SegCs  = cs64_sel;
        context->SegSs  = ds64_sel;
        context->ContextFlags |= CONTEXT_CONTROL;
    }
    if (needed_flags & CONTEXT_SEGMENTS)
    {
        context->SegDs  = ds64_sel;
        context->SegEs  = ds64_sel;
        context->SegFs  = amd64_data->fs;
        context->SegGs  = ds64_sel;
        context->ContextFlags |= CONTEXT_SEGMENTS;
    }
    if (needed_flags & CONTEXT_FLOATING_POINT)
    {
        if (!user_shared_data->XState.CompactionEnabled ||
            (frame->xstate.Mask & XSTATE_MASK_LEGACY_FLOATING_POINT))
        {
            memcpy( &context->FltSave, &frame->xsave, FIELD_OFFSET( XSAVE_FORMAT, MxCsr ));
            memcpy( context->FltSave.FloatRegisters, frame->xsave.FloatRegisters,
                    sizeof( context->FltSave.FloatRegisters ));
        }
        else
        {
            memset( &context->FltSave, 0, FIELD_OFFSET( XSAVE_FORMAT, MxCsr ));
            memset( context->FltSave.FloatRegisters, 0,
                    sizeof( context->FltSave.FloatRegisters ));
            context->FltSave.ControlWord = 0x37f;
        }

        if (!user_shared_data->XState.CompactionEnabled || (frame->xstate.Mask & XSTATE_MASK_LEGACY_SSE))
        {
            memcpy( context->FltSave.XmmRegisters, frame->xsave.XmmRegisters,
                    sizeof( context->FltSave.XmmRegisters ));
            context->FltSave.MxCsr      = frame->xsave.MxCsr;
            context->FltSave.MxCsr_Mask = frame->xsave.MxCsr_Mask;
        }
        else
        {
            memset( context->FltSave.XmmRegisters, 0,
                    sizeof( context->FltSave.XmmRegisters ));
            context->FltSave.MxCsr      = 0x1f80;
            context->FltSave.MxCsr_Mask = 0x2ffff;
        }

        context->MxCsr = context->FltSave.MxCsr;
        context->ContextFlags |= CONTEXT_FLOATING_POINT;
    }
    if ((needed_flags & CONTEXT_XSTATE) && xstate_extended_features)
    {
        CONTEXT_EX *context_ex = (CONTEXT_EX *)(context + 1);
        XSAVE_AREA_HEADER *xstate = (XSAVE_AREA_HEADER *)((char *)context_ex + context_ex->XState.Offset);
        UINT64 mask;

        if (context_ex->XState.Length < sizeof(XSAVE_AREA_HEADER) ||
            context_ex->XState.Length > xstate_size)
            return STATUS_INVALID_PARAMETER;

        if (user_shared_data->XState.CompactionEnabled)
        {
            frame->xstate.CompactionMask |= xstate_extended_features;
            mask = xstate->CompactionMask & xstate_extended_features;
            xstate->Mask = frame->xstate.Mask & mask;
            xstate->CompactionMask = 0x8000000000000000 | mask;
        }
        else
        {
            mask = xstate->Mask & xstate_extended_features;
            xstate->Mask = frame->xstate.Mask & mask;
            xstate->CompactionMask = 0;
        }
        memset( xstate->Reserved2, 0, sizeof(xstate->Reserved2) );
        if (xstate->Mask)
        {
            if (context_ex->XState.Length < xstate_get_size( xstate->CompactionMask, xstate->Mask ))
                return STATUS_BUFFER_OVERFLOW;
            copy_xstate( xstate, &frame->xstate, xstate->Mask );
            /* copy_xstate may use avx in memcpy, restore xstate not to break the tests. */
            frame->restore_flags |= CONTEXT_XSTATE;
        }
    }
    /* update the cached version of the debug registers */
    if (needed_flags & CONTEXT_DEBUG_REGISTERS)
    {
        amd64_data->dr0 = context->Dr0;
        amd64_data->dr1 = context->Dr1;
        amd64_data->dr2 = context->Dr2;
        amd64_data->dr3 = context->Dr3;
        amd64_data->dr6 = context->Dr6;
        amd64_data->dr7 = context->Dr7;
    }
    set_context_exception_reporting_flags( &context->ContextFlags, CONTEXT_SERVICE_ACTIVE );
    return STATUS_SUCCESS;
}


/***********************************************************************
 *              set_thread_wow64_context
 */
NTSTATUS set_thread_wow64_context( HANDLE handle, const void *ctx, ULONG size )
{
    BOOL self = (handle == GetCurrentThread());
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    struct amd64_thread_data *amd64_data = amd64_thread_data( data );
    I386_CONTEXT *wow_frame;
    const I386_CONTEXT *context = ctx;
    DWORD flags = context->ContextFlags & ~CONTEXT_i386;

    if (size != sizeof(I386_CONTEXT)) return STATUS_INFO_LENGTH_MISMATCH;
    if (self && !frame) return STATUS_ACCESS_DENIED;

    /* debug registers require a server call */
    if (self && (flags & CONTEXT_I386_DEBUG_REGISTERS))
        self = (amd64_data->dr0 == context->Dr0 &&
                amd64_data->dr1 == context->Dr1 &&
                amd64_data->dr2 == context->Dr2 &&
                amd64_data->dr3 == context->Dr3 &&
                amd64_data->dr6 == context->Dr6 &&
                amd64_data->dr7 == context->Dr7);

    if (!self)
    {
        NTSTATUS ret = set_thread_context( handle, context, &self, IMAGE_FILE_MACHINE_I386 );
        if (ret || !self) return ret;
        if (flags & CONTEXT_I386_DEBUG_REGISTERS)
        {
            amd64_data->dr0 = context->Dr0;
            amd64_data->dr1 = context->Dr1;
            amd64_data->dr2 = context->Dr2;
            amd64_data->dr3 = context->Dr3;
            amd64_data->dr6 = context->Dr6;
            amd64_data->dr7 = context->Dr7;
        }
        if (!(flags & ~CONTEXT_I386_DEBUG_REGISTERS)) return ret;
    }

    if (!(wow_frame = get_cpu_area( data, IMAGE_FILE_MACHINE_I386 ))) return STATUS_INVALID_PARAMETER;

    if (flags & CONTEXT_I386_INTEGER)
    {
        wow_frame->Eax = context->Eax;
        wow_frame->Ebx = context->Ebx;
        wow_frame->Ecx = context->Ecx;
        wow_frame->Edx = context->Edx;
        wow_frame->Esi = context->Esi;
        wow_frame->Edi = context->Edi;
    }
    if (flags & CONTEXT_I386_CONTROL)
    {
        WOW64_CPURESERVED *cpu = data->teb->TlsSlots[WOW64_TLS_CPURESERVED];

        wow_frame->Esp    = context->Esp;
        wow_frame->Ebp    = context->Ebp;
        wow_frame->Eip    = context->Eip;
        wow_frame->EFlags = context->EFlags;
        wow_frame->SegCs  = context->SegCs;
        wow_frame->SegSs  = context->SegSs;
        cpu->Flags |= WOW64_CPURESERVED_FLAG_RESET_STATE;
    }
    if (flags & CONTEXT_I386_SEGMENTS)
    {
        wow_frame->SegDs = ds64_sel;
        wow_frame->SegEs = ds64_sel;
        wow_frame->SegFs = amd64_data->fs;
        wow_frame->SegGs = ds64_sel;
    }
    if (flags & CONTEXT_I386_DEBUG_REGISTERS)
    {
        wow_frame->Dr0 = context->Dr0;
        wow_frame->Dr1 = context->Dr1;
        wow_frame->Dr2 = context->Dr2;
        wow_frame->Dr3 = context->Dr3;
        wow_frame->Dr6 = context->Dr6;
        wow_frame->Dr7 = context->Dr7;
    }
    if (flags & CONTEXT_I386_EXTENDED_REGISTERS)
    {
        memcpy( &frame->xsave, context->ExtendedRegisters, sizeof(frame->xsave) );
        frame->restore_flags |= CONTEXT_FLOATING_POINT;
    }
    else if (flags & CONTEXT_I386_FLOATING_POINT)
    {
        fpu_to_fpux( &frame->xsave, &context->FloatSave );
        frame->restore_flags |= CONTEXT_FLOATING_POINT;
    }
    if (flags & CONTEXT_I386_XSTATE)
    {
        CONTEXT_EX *context_ex = (CONTEXT_EX *)(context + 1);
        XSAVE_AREA_HEADER *xs = (XSAVE_AREA_HEADER *)((char *)context_ex + context_ex->XState.Offset);
        UINT64 mask = frame->xstate.Mask;

        if (user_shared_data->XState.CompactionEnabled)
            frame->xstate.CompactionMask |= xstate_extended_features;
        copy_xstate( &frame->xstate, xs, xs->Mask );
        if (xs->CompactionMask) frame->xstate.Mask |= mask & ~xs->CompactionMask;
        frame->restore_flags |= CONTEXT_XSTATE;
    }
    return STATUS_SUCCESS;
}


/***********************************************************************
 *              get_thread_wow64_context
 */
NTSTATUS get_thread_wow64_context( HANDLE handle, void *ctx, ULONG size )
{
    DWORD needed_flags;
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    struct amd64_thread_data *amd64_data = amd64_thread_data( data );
    I386_CONTEXT *wow_frame, *context = ctx;
    BOOL self = (handle == GetCurrentThread());

    if (size != sizeof(I386_CONTEXT)) return STATUS_INFO_LENGTH_MISMATCH;
    if (self && !frame) return STATUS_ACCESS_DENIED;

    needed_flags = context->ContextFlags & ~CONTEXT_i386;

    /* debug registers require a server call */
    if (needed_flags & CONTEXT_I386_DEBUG_REGISTERS) self = FALSE;

    if (!self)
    {
        NTSTATUS ret = get_thread_context( handle, context, &self, IMAGE_FILE_MACHINE_I386 );
        if (ret || !self) return ret;
        /* update the cached version of the debug registers */
        if (needed_flags & CONTEXT_I386_DEBUG_REGISTERS)
        {
            amd64_data->dr0 = context->Dr0;
            amd64_data->dr1 = context->Dr1;
            amd64_data->dr2 = context->Dr2;
            amd64_data->dr3 = context->Dr3;
            amd64_data->dr6 = context->Dr6;
            amd64_data->dr7 = context->Dr7;
        }
        if (!(needed_flags & ~CONTEXT_I386_DEBUG_REGISTERS)) return ret;
    }

    if (!(wow_frame = get_cpu_area( data, IMAGE_FILE_MACHINE_I386 ))) return STATUS_INVALID_PARAMETER;

    if (needed_flags & CONTEXT_I386_INTEGER)
    {
        context->Eax = wow_frame->Eax;
        context->Ebx = wow_frame->Ebx;
        context->Ecx = wow_frame->Ecx;
        context->Edx = wow_frame->Edx;
        context->Esi = wow_frame->Esi;
        context->Edi = wow_frame->Edi;
        context->ContextFlags |= CONTEXT_I386_INTEGER;
    }
    if (needed_flags & CONTEXT_I386_CONTROL)
    {
        context->Esp    = wow_frame->Esp;
        context->Ebp    = wow_frame->Ebp;
        context->Eip    = wow_frame->Eip;
        context->EFlags = wow_frame->EFlags;
        context->SegCs  = LOWORD(wow_frame->SegCs);
        context->SegSs  = LOWORD(wow_frame->SegSs);
        context->ContextFlags |= CONTEXT_I386_CONTROL;
    }
    if (needed_flags & CONTEXT_I386_SEGMENTS)
    {
        context->SegDs = ds64_sel;
        context->SegEs = ds64_sel;
        context->SegFs = amd64_data->fs;
        context->SegGs = ds64_sel;
        context->ContextFlags |= CONTEXT_I386_SEGMENTS;
    }
    if (needed_flags & CONTEXT_I386_EXTENDED_REGISTERS)
    {
        memcpy( context->ExtendedRegisters, &frame->xsave, sizeof(context->ExtendedRegisters) );
        context->ContextFlags |= CONTEXT_I386_EXTENDED_REGISTERS;
    }
    if (needed_flags & CONTEXT_I386_FLOATING_POINT)
    {
        fpux_to_fpu( &context->FloatSave, &frame->xsave );
        context->ContextFlags |= CONTEXT_I386_FLOATING_POINT;
    }
    if ((needed_flags & CONTEXT_I386_XSTATE) && xstate_extended_features)
    {
        CONTEXT_EX *context_ex = (CONTEXT_EX *)(context + 1);
        XSAVE_AREA_HEADER *xstate = (XSAVE_AREA_HEADER *)((char *)context_ex + context_ex->XState.Offset);
        UINT64 mask;

        if (context_ex->XState.Length < sizeof(XSAVE_AREA_HEADER) ||
            context_ex->XState.Length > xstate_size)
            return STATUS_INVALID_PARAMETER;

        if (user_shared_data->XState.CompactionEnabled)
        {
            frame->xstate.CompactionMask |= xstate_extended_features;
            mask = xstate->CompactionMask & xstate_extended_features;
            xstate->Mask = frame->xstate.Mask & mask;
            xstate->CompactionMask = 0x8000000000000000 | mask;
        }
        else
        {
            mask = xstate->Mask & xstate_extended_features;
            xstate->Mask = frame->xstate.Mask & mask;
            xstate->CompactionMask = 0;
        }
        memset( xstate->Reserved2, 0, sizeof(xstate->Reserved2) );
        if (xstate->Mask)
        {
            if (context_ex->XState.Length < xstate_get_size( xstate->CompactionMask, xstate->Mask ))
                return STATUS_BUFFER_OVERFLOW;
            copy_xstate( xstate, &frame->xstate, xstate->Mask );
            /* copy_xstate may use avx in memcpy, restore xstate not to break the tests. */
            frame->restore_flags |= CONTEXT_XSTATE;
        }
    }
    set_context_exception_reporting_flags( &context->ContextFlags, CONTEXT_SERVICE_ACTIVE );
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           setup_raise_exception
 */
static void setup_raise_exception( struct thread_data *data, ucontext_t *sigcontext,
                                   EXCEPTION_RECORD *rec, struct xcontext *xcontext )
{
    ULONG_PTR rsp;
    CONTEXT *context = &xcontext->c;
    struct exc_stack_layout *stack;
    size_t stack_size;
    NTSTATUS status;
    XSAVE_AREA_HEADER *src_xs;
    void *callback;

    status = send_debug_event( data, rec, context, TRUE );
    if (status == DBG_CONTINUE || status == DBG_EXCEPTION_HANDLED)
    {
        restore_context( data, xcontext, sigcontext );
        return;
    }

    /* fix up instruction pointer in context for EXCEPTION_BREAKPOINT */
    if (rec->ExceptionCode == EXCEPTION_BREAKPOINT) context->Rip--;

    rsp = is_16bit(sigcontext) ? get_wow_teb(data->teb)->SystemReserved1[0] : RSP_sig(sigcontext);
    rsp &= ~(ULONG_PTR)15;
    stack_size = rsp - ((rsp - sizeof(*stack) - xstate_size) & ~(ULONG_PTR)63);
    stack = virtual_setup_exception( data, (void *)rsp, stack_size, rec );
    stack->rec               = *rec;
    stack->context           = *context;
    stack->machine_frame.rip = context->Rip;
    stack->machine_frame.rsp = context->Rsp;

    if ((src_xs = xstate_from_context( context )))
    {
        XSAVE_AREA_HEADER *dst_xs = (XSAVE_AREA_HEADER *)(stack + 1);
        assert( !((ULONG_PTR)dst_xs & 63) );
        context_init_xstate( &stack->context, dst_xs );
        memset( dst_xs, 0, sizeof(*dst_xs) );
        dst_xs->CompactionMask = user_shared_data->XState.CompactionEnabled ? 0x8000000000000000 | xstate_extended_features : 0;
        copy_xstate( dst_xs, src_xs, src_xs->Mask );
    }
    else
    {
        context_init_xstate( &stack->context, NULL );
    }

    CS_sig(sigcontext)  = cs64_sel;
#ifdef __HAIKU__
    SS_sig(sigcontext)  = ds64_sel;
#endif
    RIP_sig(sigcontext) = (ULONG_PTR)pKiUserExceptionDispatcher;
    RSP_sig(sigcontext) = (ULONG_PTR)stack;
    /* clear single-step, direction, and align check flag */
    EFL_sig(sigcontext) &= ~(0x100|0x400|0x40000);
    if ((callback = instrumentation_callback))
    {
        R10_sig(sigcontext) = RIP_sig(sigcontext);
        RIP_sig(sigcontext) = (ULONG64)callback;
    }
    leave_handler( data, sigcontext );
}


/***********************************************************************
 *           call_user_apc_dispatcher
 */
NTSTATUS call_user_apc_dispatcher( CONTEXT *context, unsigned int flags, ULONG_PTR arg1, ULONG_PTR arg2, ULONG_PTR arg3,
                                   PNTAPCFUNC func, NTSTATUS status )
{
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    ULONG64 rsp = context ? context->Rsp : frame->rsp;
    struct apc_stack_layout *stack;

    if (flags & ~SERVER_USER_APC_CALLBACK_DATA_CONTEXT) FIXME( "flags %#x are not supported.\n", flags );

    rsp &= ~15;
    stack = (struct apc_stack_layout *)rsp - 1;
    if (context)
    {
        memmove( &stack->context, context, sizeof(stack->context) );
        NtSetContextThread( GetCurrentThread(), &stack->context );
    }
    else
    {
        stack->context.ContextFlags = CONTEXT_FULL;
        NtGetContextThread( GetCurrentThread(), &stack->context );
        stack->context.Rax = status;
    }
    memset( &stack->continue_arg, 0, sizeof(stack->continue_arg) );
    stack->continue_arg.ContinueType = KCONTINUE_RESUME;
    stack->continue_arg.ContinueFlags = KCONTINUE_FLAG_TEST_ALERT | KCONTINUE_FLAG_DELIVER_APC;
    stack->context.P1Home    = arg1;
    if (flags & SERVER_USER_APC_CALLBACK_DATA_CONTEXT)
    {
        stack->callback_data.ContextRecord = &stack->context;
        stack->callback_data.Parameter = arg2;
        stack->callback_data.Reserved0 = 0;
        stack->callback_data.Reserved1 = 0;
        stack->context.P2Home = (ULONG_PTR)&stack->callback_data;
    }
    else stack->context.P2Home = arg2;
    stack->context.P3Home    = arg3;
    stack->context.P4Home    = (ULONG64)func;
    stack->machine_frame.rip = stack->context.Rip;
    stack->machine_frame.rsp = stack->context.Rsp;
    frame->rbp = stack->context.Rbp;
    frame->rsp = (ULONG64)stack;
    frame->rip = (ULONG64)pKiUserApcDispatcher;
    frame->restore_flags |= CONTEXT_CONTROL;
    return status;
}


/***********************************************************************
 *           call_raise_user_exception_dispatcher
 */
void call_raise_user_exception_dispatcher( struct thread_data *data )
{
    get_syscall_frame(data)->rip = (UINT64)pKiRaiseUserExceptionDispatcher;
}


/***********************************************************************
 *           call_user_exception_dispatcher
 */
NTSTATUS call_user_exception_dispatcher( struct thread_data *data, EXCEPTION_RECORD *rec, CONTEXT *context )
{
    struct syscall_frame *frame = get_syscall_frame( data );
    struct exc_stack_layout *stack;
    NTSTATUS status = NtSetContextThread( GetCurrentThread(), context );

    if (status) return status;
    stack = (struct exc_stack_layout *)((context->Rsp - sizeof(*stack) - xstate_size) & ~(ULONG_PTR)63);
    memmove( &stack->context, context, sizeof(*context) );

    if ((context->ContextFlags & CONTEXT_XSTATE) == CONTEXT_XSTATE)
    {
        XSAVE_AREA_HEADER *dst_xs = (XSAVE_AREA_HEADER *)(stack + 1);
        assert( !((ULONG_PTR)dst_xs & 63) );
        context_init_xstate( &stack->context, dst_xs );
        memcpy( dst_xs, &frame->xstate, xstate_size );
    }
    else context_init_xstate( &stack->context, NULL );

    stack->rec = *rec;
    /* fix up instruction pointer in context for EXCEPTION_BREAKPOINT */
    if (stack->rec.ExceptionCode == EXCEPTION_BREAKPOINT) stack->context.Rip--;
    stack->machine_frame.rip = stack->context.Rip;
    stack->machine_frame.rsp = stack->context.Rsp;
    frame->rbp = stack->context.Rbp;
    frame->rsp = (ULONG64)stack;
    frame->rip = (ULONG64)pKiUserExceptionDispatcher;
    frame->restore_flags |= CONTEXT_CONTROL;
    return status;
}


#ifdef __HAIKU__
/***********************************************************************
 *           haiku_set_fs_base_regs
 *
 * Switch the %fs base to %rdi from the dispatchers, which cannot spare any register: keeps them all, on any stack.
 */
extern void haiku_set_fs_base_regs(void);
__ASM_GLOBAL_FUNC( haiku_set_fs_base_regs,
                   "pushq %rbp\n\t"
                   "movq %rsp,%rbp\n\t"
                   "andq $~15,%rsp\n\t"
                   "pushq %rax\n\t"
                   "pushq %rcx\n\t"
                   "pushq %rdx\n\t"
                   "pushq %rsi\n\t"
                   "pushq %rdi\n\t"
                   "pushq %r8\n\t"
                   "pushq %r9\n\t"
                   "pushq %r10\n\t"
                   "pushq %r11\n\t"
                   "subq $8,%rsp\n\t"
                   "call " __ASM_NAME("haiku_set_fs_base") "\n\t"
                   "addq $8,%rsp\n\t"
                   "popq %r11\n\t"
                   "popq %r10\n\t"
                   "popq %r9\n\t"
                   "popq %r8\n\t"
                   "popq %rdi\n\t"
                   "popq %rsi\n\t"
                   "popq %rdx\n\t"
                   "popq %rcx\n\t"
                   "popq %rax\n\t"
                   "movq %rbp,%rsp\n\t"
                   "popq %rbp\n\t"
                   "ret" )
#endif


/***********************************************************************
 *           call_user_mode_callback
 */
extern NTSTATUS call_user_mode_callback( ULONG64 user_rsp, void **ret_ptr, ULONG *ret_len, void *func, TEB *teb );
__ASM_GLOBAL_FUNC( call_user_mode_callback,
                   "subq $0x58,%rsp\n\t"
                   __ASM_CFI(".cfi_adjust_cfa_offset 0x58\n\t")
                   "movq %rbp,0x50(%rsp)\n\t"
                   __ASM_CFI(".cfi_rel_offset %rbp,0x50\n\t")
                   "leaq 0x50(%rsp),%rbp\n\t"
                   __ASM_CFI(".cfi_def_cfa_register %rbp\n\t")
                   "movq %rbx,-0x08(%rbp)\n\t"
                   __ASM_CFI(".cfi_rel_offset %rbx,-0x08\n\t")
                   "movq %r12,-0x10(%rbp)\n\t"
                   __ASM_CFI(".cfi_rel_offset %r12,-0x10\n\t")
                   "movq %r13,-0x18(%rbp)\n\t"
                   __ASM_CFI(".cfi_rel_offset %r13,-0x18\n\t")
                   "movq %r14,-0x20(%rbp)\n\t"
                   __ASM_CFI(".cfi_rel_offset %r14,-0x20\n\t")
                   "movq %r15,-0x28(%rbp)\n\t"
                   __ASM_CFI(".cfi_rel_offset %r15,-0x28\n\t")
                   "stmxcsr -0x30(%rbp)\n\t"
                   "fnstcw -0x2c(%rbp)\n\t"
                   "movq %r8,%r13\n\t"         /* teb */
                   "movq %rsi,-0x38(%rbp)\n\t" /* ret_ptr */
                   "movq %rdx,-0x40(%rbp)\n\t" /* ret_len */
                   "movq (%r13),%rax\n\t"      /* NtCurrentTeb()->Tib.ExceptionList */
                   "movq %rax,-0x48(%rbp)\n\t"
                   "subq 0x328(%r13),%rsp\n\t" /* amd64_thread_data()->frame_size */
                   "andq $~63,%rsp\n\t"
                   "leaq 0x10(%rbp),%rax\n\t"
                   "movq %rax,0xa8(%rsp)\n\t"  /* frame->syscall_cfa */
                   "movw %cs,0x78(%rsp)\n\t"   /* frame->cs */
                   "movw %ss,0x90(%rsp)\n\t"   /* frame->ss */
                   "movq 0x378(%r13),%r14\n\t" /* thread_data->syscall_frame */
                   "movq %r14,0xa0(%rsp)\n\t"  /* frame->prev_frame */
                   "movq %rsp,0x378(%r13)\n\t" /* thread_data->syscall_frame */
                   "testl $1,0x380(%r13)\n\t"  /* thread_data->syscall_trace */
                   "jz 1f\n\t"
                   "movq %rdi,%r12\n\t"        /* user_rsp */
                   "movl 0x2c(%r12),%edi\n\t"  /* id */
                   "movq %rdi,-0x50(%rbp)\n\t"
                   "movq %rcx,%r15\n\t"        /* func */
                   "movq 0x20(%r12),%rsi\n\t"  /* args */
                   "movl 0x28(%r12),%edx\n\t"  /* len */
                   "call " __ASM_NAME("trace_usercall") "\n\t"
                   "movq %r12,%rdi\n\t"        /* user_rsp */
                   "movq %r15,%rcx\n"          /* func */
                   /* switch to user stack */
                   "1:\n\t"
#ifdef __HAIKU__
                   "movq 0x348(%r13),%r10\n\t"   /* amd64_thread_data()->wow_fs_base */
                   "testq %r10,%r10\n\t"
                   "jz 2f\n\t"
                   "pushq %rdi\n\t"
                   "movq %r10,%rdi\n\t"
                   "call " __ASM_NAME("haiku_set_fs_base_regs") "\n\t"
                   "popq %rdi\n"
                   "2:\n\t"
#endif
                   "movq %rdi,%rsp\n\t"        /* user_rsp */
                   "movq 0x98(%r14),%rbp\n\t"  /* prev_frame->rbp */
                   "ldmxcsr 0xd8(%r14)\n\t"    /* prev_frame->xsave.MxCsr */
#if defined(__linux__) || defined(__FreeBSD__) || defined(__HAIKU__)
                   "movb $1,0x340(%r13)\n\t"   /* amd64_thread_data()->syscall_dispatch */
                   "movw 0x338(%r13),%ax\n"    /* amd64_thread_data()->fs */
                   "testw %ax,%ax\n\t"
                   "jz 1f\n\t"
                   "movw %ax,%fs\n"
                   "1:\n\t"
#elif defined __APPLE__
                   "movq %rcx,%r10\n\t"
                   "movq %r13,%rdi\n\t"
                   "xorl %esi,%esi\n\t"
                   "movl $0x3000003,%eax\n\t"  /* _thread_set_tsd_base */
                   "syscall\n\t"
                   "movq %r10,%rcx\n\t"
#endif
                   "movq 0x330(%r13),%r10\n\t" /* amd64_thread_data()->instrumentation_callback */
                   "movq (%r10),%r10\n\t"
                   "test %r10,%r10\n\t"
                   "jz 1f\n\t"
                   "xchgq %rcx,%r10\n"
                   "1:\n\t"
                   "xor %rbx,%rbx\n\t"
                   "xor %r12,%r12\n\t"
                   "xor %r13,%r13\n\t"
                   "xor %r14,%r14\n\t"
                   "xor %r15,%r15\n\t"
                   "jmpq *%rcx" )          /* func */


/***********************************************************************
 *           user_mode_callback_return
 */
extern void DECLSPEC_NORETURN user_mode_callback_return( void *ret_ptr, ULONG ret_len,
                                                         NTSTATUS status, TEB *teb );
__ASM_GLOBAL_FUNC( user_mode_callback_return,
                   "movq 0x378(%rcx),%r10\n\t" /* thread_data->syscall_frame */
                   "movq 0xa0(%r10),%r11\n\t"  /* frame->prev_frame */
                   "movq %r11,0x378(%rcx)\n\t" /* syscall_frame = prev_frame */
                   "movq 0xa8(%r10),%rbp\n\t"  /* frame->syscall_cfa */
                   "subq $0x10,%rbp\n\t"
                   __ASM_CFI(".cfi_def_cfa_register %rbp\n\t")
                   __ASM_CFI(".cfi_rel_offset %rbx,-0x08\n\t")
                   __ASM_CFI(".cfi_rel_offset %r12,-0x10\n\t")
                   __ASM_CFI(".cfi_rel_offset %r13,-0x18\n\t")
                   __ASM_CFI(".cfi_rel_offset %r14,-0x20\n\t")
                   __ASM_CFI(".cfi_rel_offset %r15,-0x28\n\t")
                   "movq -0x48(%rbp),%rax\n\t"
                   "movq %rax,(%rcx)\n\t"      /* teb->Tib.ExceptionList */
                   "movq -0x38(%rbp),%r10\n\t" /* ret_ptr */
                   "movq -0x40(%rbp),%r11\n\t" /* ret_len */
                   "movq %rdi,(%r10)\n\t"
                   "movl %esi,(%r11)\n\t"
                   "testl $1,0x380(%rcx)\n\t"  /* thread_data->syscall_trace */
                   "jz 1f\n\t"
                   "leaq -0x50(%rbp),%rsp\n\t"
                   "movq %rdx,%r15\n\t"        /* status */
                   "movq -0x50(%rbp),%rcx\n\t" /* id */
                   "call " __ASM_NAME("trace_userret") "\n\t"
                   "movq %r15,%rdx\n"
                   "1:\tldmxcsr -0x30(%rbp)\n\t"
                   "fnclex\n\t"
                   "fldcw -0x2c(%rbp)\n\t"
                   "movq -0x28(%rbp),%r15\n\t"
                   __ASM_CFI(".cfi_same_value %r15\n\t")
                   "movq -0x20(%rbp),%r14\n\t"
                   __ASM_CFI(".cfi_same_value %r14\n\t")
                   "movq -0x18(%rbp),%r13\n\t"
                   __ASM_CFI(".cfi_same_value %r13\n\t")
                   "movq -0x10(%rbp),%r12\n\t"
                   __ASM_CFI(".cfi_same_value %r12\n\t")
                   "movq -0x08(%rbp),%rbx\n\t"
                   __ASM_CFI(".cfi_same_value %rbx\n\t")
                   "leave\n"
                   __ASM_CFI(".cfi_def_cfa %rsp,8\n\t")
                   __ASM_CFI(".cfi_same_value %rbp\n\t")
                   "movq %rdx,%rax\n\t"
                   "retq" )


/***********************************************************************
 *           user_mode_abort_thread
 */
extern void DECLSPEC_NORETURN user_mode_abort_thread( NTSTATUS status, struct syscall_frame *frame );
__ASM_GLOBAL_FUNC( user_mode_abort_thread,
                   "movq 0xa8(%rsi),%rbp\n\t"  /* frame->syscall_cfa */
                   "subq $0x10,%rbp\n\t"
                   /* switch to kernel stack */
                   "movq %rbp,%rsp\n\t"
                   __ASM_CFI(".cfi_def_cfa %rbp,0x10\n\t")
                   __ASM_CFI(".cfi_offset %rip,-0x08\n\t")
                   __ASM_CFI(".cfi_offset %rbp,-0x10\n\t")
                   __ASM_CFI(".cfi_offset %rbx,-0x18\n\t")
                   __ASM_CFI(".cfi_offset %r12,-0x20\n\t")
                   __ASM_CFI(".cfi_offset %r13,-0x28\n\t")
                   __ASM_CFI(".cfi_offset %r14,-0x30\n\t")
                   __ASM_CFI(".cfi_offset %r15,-0x38\n\t")
                   "call " __ASM_NAME("abort_thread") )


/***********************************************************************
 *           KeUserModeCallback
 */
NTSTATUS KeUserModeCallback( ULONG id, const void *args, ULONG len, void **ret_ptr, ULONG *ret_len )
{
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    ULONG64 rsp = (frame->rsp - offsetof( struct callback_stack_layout, args_data[len] )) & ~15;
    struct callback_stack_layout *stack = (struct callback_stack_layout *)rsp;

    if ((char *)get_kernel_stack( data ) + min_kernel_stack > (char *)&frame) return STATUS_STACK_OVERFLOW;

    stack->args              = stack->args_data;
    stack->len               = len;
    stack->id                = id;
    stack->machine_frame.rip = frame->rip;
    stack->machine_frame.rsp = frame->rsp;
    memcpy( stack->args_data, args, len );
    return call_user_mode_callback( rsp, ret_ptr, ret_len, pKiUserCallbackDispatcher, data->teb );
}


/***********************************************************************
 *           NtCallbackReturn  (NTDLL.@)
 */
NTSTATUS WINAPI NtCallbackReturn( void *ret_ptr, ULONG ret_len, NTSTATUS status )
{
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );

    if (!frame->prev_frame) return STATUS_NO_CALLBACK_ACTIVE;
    user_mode_callback_return( ret_ptr, ret_len, status, data->teb );
}


/***********************************************************************
 *           is_privileged_instr
 *
 * Check if the fault location is a privileged instruction.
 */
static inline DWORD is_privileged_instr( CONTEXT *context )
{
    BYTE instr[16];
    unsigned int i, prefix_count = 0;
    unsigned int len = virtual_uninterrupted_read_memory( (BYTE *)context->Rip, instr, sizeof(instr) );

    for (i = 0; i < len; i++) switch (instr[i])
    {
    /* instruction prefixes */
    case 0x2e:  /* %cs: */
    case 0x36:  /* %ss: */
    case 0x3e:  /* %ds: */
    case 0x26:  /* %es: */
    case 0x40:  /* rex */
    case 0x41:  /* rex */
    case 0x42:  /* rex */
    case 0x43:  /* rex */
    case 0x44:  /* rex */
    case 0x45:  /* rex */
    case 0x46:  /* rex */
    case 0x47:  /* rex */
    case 0x48:  /* rex */
    case 0x49:  /* rex */
    case 0x4a:  /* rex */
    case 0x4b:  /* rex */
    case 0x4c:  /* rex */
    case 0x4d:  /* rex */
    case 0x4e:  /* rex */
    case 0x4f:  /* rex */
    case 0x64:  /* %fs: */
    case 0x65:  /* %gs: */
    case 0x66:  /* opcode size */
    case 0x67:  /* addr size */
    case 0xf0:  /* lock */
    case 0xf2:  /* repne */
    case 0xf3:  /* repe */
        if (++prefix_count >= 15) return EXCEPTION_ILLEGAL_INSTRUCTION;
        continue;

    case 0x0f: /* extended instruction */
        if (i == len - 1) return 0;
        switch (instr[i + 1])
        {
        case 0x06: /* clts */
        case 0x08: /* invd */
        case 0x09: /* wbinvd */
        case 0x20: /* mov crX, reg */
        case 0x21: /* mov drX, reg */
        case 0x22: /* mov reg, crX */
        case 0x23: /* mov reg drX */
            return EXCEPTION_PRIV_INSTRUCTION;
        }
        return 0;
    case 0x6c: /* insb (%dx) */
    case 0x6d: /* insl (%dx) */
    case 0x6e: /* outsb (%dx) */
    case 0x6f: /* outsl (%dx) */
    case 0xcd: /* int $xx */
    case 0xe4: /* inb al,XX */
    case 0xe5: /* in (e)ax,XX */
    case 0xe6: /* outb XX,al */
    case 0xe7: /* out XX,(e)ax */
    case 0xec: /* inb (%dx),%al */
    case 0xed: /* inl (%dx),%eax */
    case 0xee: /* outb %al,(%dx) */
    case 0xef: /* outl %eax,(%dx) */
    case 0xf4: /* hlt */
    case 0xfa: /* cli */
    case 0xfb: /* sti */
        return EXCEPTION_PRIV_INSTRUCTION;
    default:
        return 0;
    }
    return 0;
}


#ifdef __HAIKU__
/* Haiku's ucontext has no error code (ERROR_sig is 0), so a "int $n" that faults (n is not one of the interrupts user code may
 * use) could not be told from a privileged instruction: __fastfail (int $0x29), int $0x2c and int $0x2d, which Windows programs use,
 * were all reported as EXCEPTION_PRIV_INSTRUCTION.  The error code the CPU pushes for "int $n" is (n << 3) | 2: work it out from
 * the instruction. */
static WORD haiku_int_error_code( const CONTEXT *context )
{
    BYTE instr[2];

    if (virtual_uninterrupted_read_memory( (BYTE *)context->Rip, instr, sizeof(instr) ) == sizeof(instr) && instr[0] == 0xcd)
        return (instr[1] << 3) | 2;
    return 0;
}
#endif


/***********************************************************************
 *           handle_interrupt
 *
 * Handle an interrupt.
 */
static inline BOOL handle_interrupt( struct thread_data *data, unsigned int interrupt, ucontext_t *sigcontext,
                                     EXCEPTION_RECORD *rec, struct xcontext *xcontext )
{
    CONTEXT *context = &xcontext->c;

    switch (interrupt)
    {
    case 0x29:
        /* __fastfail: process state is corrupted */
        rec->ExceptionCode = STATUS_STACK_BUFFER_OVERRUN;
        rec->ExceptionFlags = EXCEPTION_NONCONTINUABLE;
        rec->NumberParameters = 1;
        rec->ExceptionInformation[0] = context->Rcx;
        NtRaiseException( rec, context, FALSE );
        return TRUE;
    case 0x2c:
        rec->ExceptionCode = STATUS_ASSERTION_FAILURE;
        break;
    case 0x2d:
        if (CS_sig(sigcontext) == cs64_sel)
        {
            switch (context->Rax)
            {
            case 1: /* BREAKPOINT_PRINT */
            case 3: /* BREAKPOINT_LOAD_SYMBOLS */
            case 4: /* BREAKPOINT_UNLOAD_SYMBOLS */
            case 5: /* BREAKPOINT_COMMAND_STRING (>= Win2003) */
                RIP_sig(sigcontext) += 3;
                leave_handler( data, sigcontext );
                return TRUE;
            }
        }
        context->Rip += 3;
        rec->ExceptionCode = EXCEPTION_BREAKPOINT;
        rec->ExceptionAddress = (void *)context->Rip;
        rec->NumberParameters = 1;
        rec->ExceptionInformation[0] = context->Rax;
        break;
    default:
        return FALSE;
    }
    setup_raise_exception( data, sigcontext, rec, xcontext );
    return TRUE;
}


#pragma pack(push,1)
union atl_thunk
{
    struct
    {
        UINT  movl;  /* movl this,4(%esp) */
        UINT  this;
        BYTE  jmp;   /* jmp func */
        int   func;
    } t1;
    struct
    {
        BYTE  movl;  /* movl this,ecx */
        UINT  this;
        BYTE  jmp;   /* jmp func */
        int   func;
    } t2;
    struct
    {
        BYTE  movl1; /* movl this,edx */
        UINT  this;
        BYTE  movl2; /* movl func,ecx */
        UINT  func;
        WORD  jmp;   /* jmp ecx */
    } t3;
    struct
    {
        BYTE  movl1; /* movl this,ecx */
        UINT  this;
        BYTE  movl2; /* movl func,eax */
        UINT  func;
        WORD  jmp;   /* jmp eax */
    } t4;
    struct
    {
        UINT  inst1; /* pop ecx
                      * pop eax
                      * push ecx
                      * jmp 4(%eax) */
        WORD  inst2;
    } t5;
};
#pragma pack(pop)

/**********************************************************************
 *		check_atl_thunk
 *
 * Check if code destination is an ATL thunk, and emulate it if so.
 */
static BOOL check_atl_thunk( struct thread_data *data, ucontext_t *sigcontext,
                             EXCEPTION_RECORD *rec, CONTEXT *context )
{
    const union atl_thunk *thunk = (const union atl_thunk *)rec->ExceptionInformation[1];
    union atl_thunk thunk_copy;
    SIZE_T thunk_len;

    if (CS_sig(sigcontext) == cs64_sel) return FALSE;

    thunk_len = virtual_uninterrupted_read_memory( thunk, &thunk_copy, sizeof(*thunk) );
    if (!thunk_len) return FALSE;

    if (thunk_len >= sizeof(thunk_copy.t1) &&
        thunk_copy.t1.movl == 0x042444c7 &&
        thunk_copy.t1.jmp == 0xe9)
    {
        if (!virtual_uninterrupted_write_memory( (DWORD *)context->Rsp + 1,
                                                 &thunk_copy.t1.this, sizeof(DWORD) ))
        {
            RIP_sig(sigcontext) = (DWORD_PTR)(&thunk->t1.func + 1) + thunk_copy.t1.func;
            TRACE( "emulating ATL thunk type 1 at %p, func=%p arg=%08x\n",
                   thunk, (void *)RIP_sig(sigcontext), thunk_copy.t1.this );
            goto done;
        }
    }
    else if (thunk_len >= sizeof(thunk_copy.t2) &&
             thunk_copy.t2.movl == 0xb9 &&
             thunk_copy.t2.jmp == 0xe9)
    {
        RCX_sig(sigcontext) = thunk_copy.t2.this;
        RIP_sig(sigcontext) = (DWORD_PTR)(&thunk->t2.func + 1) + thunk_copy.t2.func;
        TRACE( "emulating ATL thunk type 2 at %p, func=%p ecx=%p\n", thunk,
               (void *)RIP_sig(sigcontext), (void *)RCX_sig(sigcontext) );
        goto done;
    }
    else if (thunk_len >= sizeof(thunk_copy.t3) &&
             thunk_copy.t3.movl1 == 0xba &&
             thunk_copy.t3.movl2 == 0xb9 &&
             thunk_copy.t3.jmp == 0xe1ff)
    {
        RDX_sig(sigcontext) = thunk_copy.t3.this;
        RCX_sig(sigcontext) = thunk_copy.t3.func;
        RIP_sig(sigcontext) = thunk_copy.t3.func;
        TRACE( "emulating ATL thunk type 3 at %p, func=%p ecx=%p edx=%p\n", thunk,
               (void *)RIP_sig(sigcontext), (void *)RCX_sig(sigcontext), (void *)RDX_sig(sigcontext) );
        goto done;
    }
    else if (thunk_len >= sizeof(thunk_copy.t4) &&
             thunk_copy.t4.movl1 == 0xb9 &&
             thunk_copy.t4.movl2 == 0xb8 &&
             thunk_copy.t4.jmp == 0xe0ff)
    {
        RCX_sig(sigcontext) = thunk_copy.t4.this;
        RAX_sig(sigcontext) = thunk_copy.t4.func;
        RIP_sig(sigcontext) = thunk_copy.t4.func;
        TRACE( "emulating ATL thunk type 4 at %p, func=%p eax=%p ecx=%p\n", thunk,
               (void *)RIP_sig(sigcontext), (void *)RAX_sig(sigcontext), (void *)RCX_sig(sigcontext) );
        goto done;
    }
    else if (thunk_len >= sizeof(thunk_copy.t5) &&
             thunk_copy.t5.inst1 == 0xff515859 &&
             thunk_copy.t5.inst2 == 0x0460)
    {
        DWORD func, sp[2];
        if (virtual_uninterrupted_read_memory( (DWORD *)context->Rsp, sp, sizeof(sp) ) == sizeof(sp) &&
            virtual_uninterrupted_read_memory( (DWORD *)(ULONG_PTR)sp[1] + 1, &func, sizeof(DWORD) ) == sizeof(DWORD) &&
            !virtual_uninterrupted_write_memory( (DWORD *)context->Rsp + 1, &sp[0], sizeof(sp[0]) ))
        {
            RCX_sig(sigcontext) = sp[0];
            RAX_sig(sigcontext) = sp[1];
            RSP_sig(sigcontext) += sizeof(DWORD);
            RIP_sig(sigcontext) = func;
            TRACE( "emulating ATL thunk type 5 at %p, func=%p eax=%p ecx=%p esp=%p\n",
                   thunk, (void *)RIP_sig(sigcontext), (void *)RAX_sig(sigcontext),
                   (void *)RCX_sig(sigcontext), (void *)RSP_sig(sigcontext) );
            goto done;
        }
    }
    return FALSE;

 done:
    leave_handler( data, sigcontext );
    return TRUE;
}


/***********************************************************************
 *           handle_syscall_fault
 *
 * Handle a page fault happening during a system call.
 */
static BOOL handle_syscall_fault( struct thread_data *data, ucontext_t *sigcontext, EXCEPTION_RECORD *rec, CONTEXT *context )
{
    struct syscall_frame *frame;
    DWORD i;

    if (!is_inside_syscall( data, RSP_sig(sigcontext) )) return FALSE;

    TRACE_(seh)( "code=%x flags=%x addr=%p ip=%lx\n",
                 rec->ExceptionCode, rec->ExceptionFlags, rec->ExceptionAddress, context->Rip );
    for (i = 0; i < rec->NumberParameters; i++)
        TRACE_(seh)( " info[%d]=%016lx\n", i, rec->ExceptionInformation[i] );
    TRACE_(seh)( " rax=%016lx rbx=%016lx rcx=%016lx rdx=%016lx\n",
                 context->Rax, context->Rbx, context->Rcx, context->Rdx );
    TRACE_(seh)( " rsi=%016lx rdi=%016lx rbp=%016lx rsp=%016lx\n",
                 context->Rsi, context->Rdi, context->Rbp, context->Rsp );
    TRACE_(seh)( "  r8=%016lx  r9=%016lx r10=%016lx r11=%016lx\n",
                 context->R8, context->R9, context->R10, context->R11 );
    TRACE_(seh)( " r12=%016lx r13=%016lx r14=%016lx r15=%016lx\n",
                 context->R12, context->R13, context->R14, context->R15 );

    { ULONG64 *sp = (ULONG64 *)context->Rsp; for (i = 0; i < 12; i++) TRACE_(seh)( " sp[%d]=%016lx\n", i, (long)sp[i] ); } /* TEMP */
    if (data->jmp_buf)
    {
        TRACE_(seh)( "returning to handler\n" );
        RDI_sig(sigcontext) = (ULONG_PTR)data->jmp_buf;
        RSI_sig(sigcontext) = 1;
        RIP_sig(sigcontext) = (ULONG_PTR)longjmp;
        data->jmp_buf = NULL;
        return TRUE;
    }
    if ((frame = get_syscall_frame( data )))
    {
        TRACE_(seh)( "returning to user mode ip=%016lx ret=%08x\n", frame->rip, rec->ExceptionCode );
        RAX_sig(sigcontext) = rec->ExceptionCode;
        R13_sig(sigcontext) = (ULONG_PTR)data->teb;
        RSP_sig(sigcontext) = (ULONG_PTR)frame;
        RIP_sig(sigcontext) = (ULONG_PTR)__wine_syscall_dispatcher_return;
        return TRUE;
    }
    return FALSE;
}


/***********************************************************************
 *           handle_syscall_trap
 *
 * Handle a trap exception during a system call.
 */
static BOOL handle_syscall_trap( struct thread_data *data, ucontext_t *sigcontext, siginfo_t *siginfo )
{
    struct syscall_frame *frame = get_syscall_frame( data );

    /* disallow single-stepping through a syscall */

    if ((void *)RIP_sig( sigcontext ) == __wine_syscall_dispatcher
        || (void *)RIP_sig( sigcontext ) == __wine_syscall_dispatcher_instrumentation)
    {
        extern const void *__wine_syscall_dispatcher_prolog_end_ptr;

        RIP_sig( sigcontext ) = (ULONG64)__wine_syscall_dispatcher_prolog_end_ptr;
    }
    else if ((void *)RIP_sig( sigcontext ) == __wine_unix_call_dispatcher)
    {
        extern const void *__wine_unix_call_dispatcher_prolog_end_ptr;

        RIP_sig( sigcontext ) = (ULONG64)__wine_unix_call_dispatcher_prolog_end_ptr;
        R10_sig( sigcontext ) = RCX_sig( sigcontext );
        fixup_frame_fpu_state( frame, sigcontext );
    }
    else if (siginfo->si_code == 4 /* TRAP_HWBKPT */ &&
             (is_inside_syscall( data, RSP_sig(sigcontext) ) ||
              is_inside_signal_stack( data, (void *)RSP_sig(sigcontext) )))
    {
        TRACE_(seh)( "ignoring HWBKPT rip=%p\n", (void *)RIP_sig(sigcontext) );
        return TRUE;
    }
    else return FALSE;

    TRACE_(seh)( "ignoring trap in syscall rip=%p eflags=%08x\n",
                 (void *)RIP_sig(sigcontext), (ULONG)EFL_sig(sigcontext) );

    frame->rip = *(ULONG64 *)RSP_sig( sigcontext );
    frame->eflags = EFL_sig(sigcontext);
    frame->restore_flags = CONTEXT_CONTROL;
    if (instrumentation_callback) frame->restore_flags |= RESTORE_FLAGS_INSTRUMENTATION;

    RCX_sig( sigcontext ) = (ULONG64)frame;
    RSP_sig( sigcontext ) += sizeof(ULONG64);
    EFL_sig( sigcontext ) &= ~0x100;  /* clear single-step flag */
    return TRUE;
}


/***********************************************************************
 *           check_invalid_gsbase
 *
 * Check for fault caused by invalid %gs value (some copy protection schemes mess with it).
 */
static inline BOOL check_invalid_gsbase( struct thread_data *data, ucontext_t *ucontext )
{
    extern const void *__wine_syscall_dispatcher_gs_load_ptr;
    extern const void *__wine_unix_call_dispatcher_gs_load_ptr;

    const void *rip = (void *)RIP_sig(ucontext);
    BYTE instr[16];
    unsigned int i, len, prefix_count = 0;
    ULONG_PTR cur_gsbase = 0;

    if (!data->teb) return FALSE;
    if (CS_sig(ucontext) != cs64_sel) return FALSE;
    if (((ERROR_sig(ucontext) >> 1) & 0x09) == EXCEPTION_EXECUTE_FAULT) return FALSE;

#ifdef __linux__
    if (user_shared_data->ProcessorFeatures[PF_RDWRFSGSBASE_AVAILABLE])
        __asm__("rdgsbase %0" : "=r" (cur_gsbase));
    else
        arch_prctl( ARCH_GET_GS, &cur_gsbase );
#elif defined(__FreeBSD__) || defined(__FreeBSD_kernel__)
    amd64_get_gsbase( (void**)&cur_gsbase );
#elif defined(__NetBSD__)
    sysarch( X86_64_GET_GSBASE, &cur_gsbase );
#elif defined(__APPLE__)
    /* init_handler() has already reset GSBASE, we can't determine what it was before the signal */
#endif

    if (cur_gsbase == (ULONG_PTR)data->teb) return FALSE;

    if (rip != __wine_syscall_dispatcher_gs_load_ptr && rip != __wine_unix_call_dispatcher_gs_load_ptr)
    {
        len = virtual_uninterrupted_read_memory( rip, instr, sizeof(instr) );
        if (!len) return FALSE;

        for (i = 0; i < len; i++)
        {
            switch (instr[i])
            {
            /* instruction prefixes */
            case 0x2e:  /* %cs: */
            case 0x36:  /* %ss: */
            case 0x3e:  /* %ds: */
            case 0x26:  /* %es: */
            case 0x40:  /* rex */
            case 0x41:  /* rex */
            case 0x42:  /* rex */
            case 0x43:  /* rex */
            case 0x44:  /* rex */
            case 0x45:  /* rex */
            case 0x46:  /* rex */
            case 0x47:  /* rex */
            case 0x48:  /* rex */
            case 0x49:  /* rex */
            case 0x4a:  /* rex */
            case 0x4b:  /* rex */
            case 0x4c:  /* rex */
            case 0x4d:  /* rex */
            case 0x4e:  /* rex */
            case 0x4f:  /* rex */
            case 0x64:  /* %fs: */
            case 0x66:  /* opcode size */
            case 0x67:  /* addr size */
            case 0xf0:  /* lock */
            case 0xf2:  /* repne */
            case 0xf3:  /* repe */
                if (++prefix_count >= 15) return FALSE;
                continue;
            case 0x65:  /* %gs: */
                break;
            default:
                return FALSE;
            }
            break;
        }
    }

    TRACE( "gsbase %016lx teb %p at instr %p, fixing up\n", cur_gsbase, data->teb, instr );

#ifdef __linux__
    arch_prctl( ARCH_SET_GS, data->teb );
#elif defined(__FreeBSD__) || defined(__FreeBSD_kernel__)
    amd64_set_gsbase( data->teb );
#elif defined(__NetBSD__)
    sysarch( X86_64_SET_GSBASE, &data->teb );
#elif defined(__APPLE__)
    /* leave_handler() will set GSBASE to the TEB */
#endif
    return TRUE;
}

NTSTATUS static LdrFindEntryForAddress2( const void *addr, PLDR_DATA_TABLE_ENTRY *pmod )
{
    PLIST_ENTRY mark, entry;
    PLDR_DATA_TABLE_ENTRY mod;

    mark = &NtCurrentTeb()->Peb->LdrData->InMemoryOrderModuleList;
    for (entry = mark->Flink; entry != mark; entry = entry->Flink)
    {
        mod = CONTAINING_RECORD(entry, LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks);
        if (mod->DllBase <= addr &&
            (const char *)addr < (char*)mod->DllBase + mod->SizeOfImage)
        {
            *pmod = mod;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_NO_MORE_ENTRIES;
}

#ifdef __HAIKU__
/* Haiku's ucontext has no trap number (TRAP_sig is always "page fault"), so every signal looked like a page fault: an illegal
 * instruction, a privileged one and int3 all arrived as access violations (int3 never came back at all). The trap is worked
 * out from the signal and its code instead. */
static int haiku_trap( int signal, const siginfo_t *siginfo )
{
    switch (signal)
    {
    case SIGILL:  return siginfo->si_code == ILL_PRVOPC ? TRAP_x86_PROTFLT : TRAP_x86_PRIVINFLT;
    case SIGTRAP: return siginfo->si_code == TRAP_TRACE ? TRAP_x86_TRCTRAP : TRAP_x86_BPTFLT;
    case SIGBUS:  /* a general protection fault (hlt, a non canonical address) arrives as SIGBUS with BUS_OBJERR */
                  return siginfo->si_code == BUS_ADRALN ? TRAP_x86_ALIGNFLT
                       : siginfo->si_code == BUS_OBJERR ? TRAP_x86_PROTFLT : TRAP_x86_PAGEFLT;
    default:      return TRAP_x86_PAGEFLT;
    }
}
#define HANDLER_TRAP(signal, siginfo, context) haiku_trap( signal, siginfo )
#else
#define HANDLER_TRAP(signal, siginfo, context) TRAP_sig( context )
#endif

#ifdef __HAIKU__
/* The signal handlers print what they got when WINE_HAIKU_TRACE_SEGV is set in the environment. (This used to be on all the
 * time and waited for a key on stdin after printing, so any page fault Wine handles itself, such as a guard page, stack growth
 * or a hardware exception, hung until Enter was pressed.) */
static int haiku_trace_segv(void)
{
    static int enabled = -1;
    if (enabled < 0) enabled = getenv( "WINE_HAIKU_TRACE_SEGV" ) != NULL;
    return enabled;
}
#endif

static void WriteRtlString(UNICODE_STRING str)
{
	for (int i = 0; i < str.Length; i++) {
		printf("%c", str.Buffer[i]);
	}
}

static void WriteModuleName(addr_t address)
{
	HMODULE hModule = NULL;
	PLDR_DATA_TABLE_ENTRY pmod = NULL;
#ifdef __HAIKU__
	/* first, and flushed: an address in a Unix library (the Vulkan driver, the sound driver, Haiku's own libraries) is not a PE module,
	 * and a thread that Wine does not know (a Haiku thread) may not get through the loader lock below */
	{
		image_info info;
		int32 cookie = 0;
		while (get_next_image_info( 0, &cookie, &info ) == B_OK)
		{
			if ((address >= (addr_t)info.text && address < (addr_t)info.text + info.text_size) ||
			    (address >= (addr_t)info.data && address < (addr_t)info.data + info.data_size))
			{
				printf("  image: %s (text at %p, offset %#lx)\n", info.name, info.text, (unsigned long)(address - (addr_t)info.text));
				break;
			}
		}
		fflush( stdout );
	}
#endif
	LdrFindEntryForAddress2(
		(void*)address,
		&pmod
	);
	hModule = pmod == NULL ? NULL : pmod->DllBase;
	printf("  hModule: %p\n", hModule);
	if (hModule != NULL)
	printf("  BaseDllName: %s\n", debugstr_w(pmod->BaseDllName.Buffer));
	printf("\n");
}

/**********************************************************************
 *		segv_handler
 *
 * Handler for SIGSEGV and related errors.
 */
static void segv_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
    struct thread_data *data;
    struct xcontext context;
    EXCEPTION_RECORD rec = { .ExceptionAddress = (void *)RIP_sig(sigcontext) };

#ifdef __HAIKU__
    /* before init_handler reads the TEB: the TEB itself may be what faulted */
    if (virtual_haiku_repair_teb( get_current_thread_data(), siginfo->si_addr )) return;
#endif
    data = init_handler( sigcontext );

#ifdef __HAIKU__
    if (haiku_trace_segv())
    {
        printf("segv_handler\n");
        printf("&segv_handler: %p\n", &segv_handler);
        printf("pKiUserExceptionDispatcher: %p\n", pKiUserExceptionDispatcher);
        printf("  thread: %" PRId32 "\n", find_thread(NULL));
        printf("  IP: %#" PRIx64 "\n", RIP_sig(sigcontext));
        printf("  SP: %#" PRIx64 "\n", RSP_sig(sigcontext));
        printf("  FP: %#" PRIx64 "\n", RBP_sig(sigcontext));
        printf("  address: %#" PRIx64 "\n", (uint64_t)(ULONG_PTR)siginfo->si_addr);
        WriteModuleName(RIP_sig(sigcontext));
        fflush(stdout);
    }
#endif

    save_context( data, &context, sigcontext );

    switch(HANDLER_TRAP( signal, siginfo, sigcontext ))
    {
    case TRAP_x86_OFLOW:   /* Overflow exception */
        rec.ExceptionCode = EXCEPTION_INT_OVERFLOW;
        break;
    case TRAP_x86_BOUND:   /* Bound range exception */
        rec.ExceptionCode = EXCEPTION_ARRAY_BOUNDS_EXCEEDED;
        break;
    case TRAP_x86_PRIVINFLT:   /* Invalid opcode exception */
        rec.ExceptionCode = EXCEPTION_ILLEGAL_INSTRUCTION;
        break;
    case TRAP_x86_STKFLT:  /* Stack fault */
        rec.ExceptionCode = EXCEPTION_STACK_OVERFLOW;
        break;
    case TRAP_x86_SEGNPFLT:  /* Segment not present exception */
    case TRAP_x86_PROTFLT:   /* General protection fault */
        {
            WORD err = ERROR_sig(sigcontext);
#ifdef __HAIKU__
            if (!err) err = haiku_int_error_code( &context.c );
#endif
            if (!err && (rec.ExceptionCode = is_privileged_instr( &context.c ))) break;
            if ((err & 7) == 2 && handle_interrupt( data, err >> 3, sigcontext, &rec, &context )) return;
            rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
            rec.NumberParameters = 2;
            rec.ExceptionInformation[0] = 0;
            /* if error contains a LDT selector, use that as fault address */
            if ((err & 7) == 4) rec.ExceptionInformation[1] = err & ~7;
            else rec.ExceptionInformation[1] = 0xffffffffffffffff;
        }
        break;
    case TRAP_x86_PAGEFLT:  /* Page fault */
        rec.NumberParameters = 2;
        rec.ExceptionInformation[0] = (ERROR_sig(sigcontext) >> 1) & 0x09;
        rec.ExceptionInformation[1] = (ULONG_PTR)siginfo->si_addr;
        if (!virtual_handle_fault( data, &rec, (void *)RSP_sig(sigcontext) ) ||
            check_invalid_gsbase( data, sigcontext ))
        {
            leave_handler( data, sigcontext );
            return;
        }
        if (rec.ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
            rec.ExceptionInformation[0] == EXCEPTION_EXECUTE_FAULT)
        {
            ULONG flags;
            NtQueryInformationProcess( GetCurrentProcess(), ProcessExecuteFlags,
                                       &flags, sizeof(flags), NULL );
            /* send EXCEPTION_EXECUTE_FAULT only if data execution prevention is enabled */
            if (!(flags & MEM_EXECUTE_OPTION_DISABLE)) rec.ExceptionInformation[0] = EXCEPTION_READ_FAULT;
            if (!(flags & MEM_EXECUTE_OPTION_DISABLE_THUNK_EMULATION) &&
                check_atl_thunk( data, sigcontext, &rec, &context.c ))
                return;
        }
        break;
    case TRAP_x86_ALIGNFLT:  /* Alignment check exception */
        if (EFL_sig(sigcontext) & 0x00040000)
        {
            EFL_sig(sigcontext) &= ~0x00040000;  /* reset AC flag */
            leave_handler( data, sigcontext );
            return;
        }
        rec.ExceptionCode = EXCEPTION_DATATYPE_MISALIGNMENT;
        break;
    default:
        ERR_(seh)( "Got unexpected trap %ld\n", (ULONG_PTR)HANDLER_TRAP( signal, siginfo, sigcontext ) );
        /* fall through */
    case TRAP_x86_NMI:       /* NMI interrupt */
    case TRAP_x86_DNA:       /* Device not available exception */
    case TRAP_x86_DOUBLEFLT: /* Double fault exception */
    case TRAP_x86_TSSFLT:    /* Invalid TSS exception */
    case TRAP_x86_MCHK:      /* Machine check exception */
    case TRAP_x86_CACHEFLT:  /* Cache flush exception */
        rec.ExceptionCode = EXCEPTION_ILLEGAL_INSTRUCTION;
        break;
    }
    if (handle_syscall_fault( data, sigcontext, &rec, &context.c )) return;
    setup_raise_exception( data, sigcontext, &rec, &context );
}


/**********************************************************************
 *		trap_handler
 *
 * Handler for SIGTRAP.
 */
static void trap_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
    struct thread_data *data = init_handler( sigcontext );
    struct xcontext context;
    EXCEPTION_RECORD rec = { .ExceptionAddress = (void *)RIP_sig(sigcontext) };

    if (handle_syscall_trap( data, sigcontext, siginfo )) return;

    save_context( data, &context, sigcontext );

    switch (HANDLER_TRAP( signal, siginfo, sigcontext ))
    {
    case TRAP_x86_TRCTRAP:
        rec.ExceptionCode = EXCEPTION_SINGLE_STEP;

        /* when single stepping can't tell whether this is a hw bp or a
         * single step interrupt. try to avoid as much overhead as possible
         * and only do a server call if there is any hw bp enabled. */
        if (!(context.c.EFlags & 0x100) || (context.c.Dr7 & 0xff))
        {
            /* (possible) hardware breakpoint, fetch the debug registers */
            DWORD saved_flags = context.c.ContextFlags;
            context.c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            NtGetContextThread(GetCurrentThread(), &context.c);
            context.c.ContextFlags |= saved_flags;  /* restore flags */
        }
        context.c.EFlags &= ~0x100;  /* clear single-step flag */
        break;
    case TRAP_x86_BPTFLT:
        rec.ExceptionAddress = (char *)rec.ExceptionAddress - 1;  /* back up over the int3 instruction */
        /* fall through */
    default:
        rec.ExceptionCode = EXCEPTION_BREAKPOINT;
        rec.NumberParameters = 1;
        rec.ExceptionInformation[0] = 0;
        break;
    }
    setup_raise_exception( data, sigcontext, &rec, &context );
}


/**********************************************************************
 *		fpe_handler
 *
 * Handler for SIGFPE.
 */
static void fpe_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
    struct thread_data *data = init_handler( sigcontext );
    struct xcontext context;
    EXCEPTION_RECORD rec = { .ExceptionAddress = (void *)RIP_sig(sigcontext) };

    save_context( data, &context, sigcontext );

    switch (siginfo->si_code)
    {
    case FPE_FLTSUB:
        rec.ExceptionCode = EXCEPTION_ARRAY_BOUNDS_EXCEEDED;
        break;
    case FPE_INTDIV:
        rec.ExceptionCode = EXCEPTION_INT_DIVIDE_BY_ZERO;
        break;
    case FPE_INTOVF:
        rec.ExceptionCode = EXCEPTION_INT_OVERFLOW;
        break;
    case FPE_FLTDIV:
        rec.ExceptionCode = EXCEPTION_FLT_DIVIDE_BY_ZERO;
        break;
    case FPE_FLTOVF:
        rec.ExceptionCode = EXCEPTION_FLT_OVERFLOW;
        break;
    case FPE_FLTUND:
        rec.ExceptionCode = EXCEPTION_FLT_UNDERFLOW;
        break;
    case FPE_FLTRES:
        rec.ExceptionCode = EXCEPTION_FLT_INEXACT_RESULT;
        break;
    case FPE_FLTINV:
    default:
        if (context.c.FltSave.StatusWord & 0x40)
            rec.ExceptionCode = EXCEPTION_FLT_STACK_CHECK;
        else
            rec.ExceptionCode = EXCEPTION_FLT_INVALID_OPERATION;
        break;
    }

    if (TRAP_sig(sigcontext) == TRAP_x86_CACHEFLT)
    {
        rec.NumberParameters = 2;
        rec.ExceptionInformation[0] = 0;
        rec.ExceptionInformation[1] = context.c.FltSave.MxCsr;
        if (CS_sig(sigcontext) != cs64_sel)
        {
            switch (siginfo->si_code)
            {
            case FPE_FLTDIV:
            case FPE_FLTINV:
                rec.ExceptionCode = STATUS_FLOAT_MULTIPLE_TRAPS;
                break;
            case FPE_FLTOVF:
            case FPE_FLTUND:
            case FPE_FLTRES:
                rec.ExceptionCode = STATUS_FLOAT_MULTIPLE_FAULTS;
                break;
            default:
                FIXME("unknown SIMD exception: %#x\n", siginfo->si_code);
                rec.ExceptionCode = STATUS_FLOAT_MULTIPLE_TRAPS;
                break;
            }
        }
    }
    setup_raise_exception( data, sigcontext, &rec, &context );
}


/**********************************************************************
 *		int_handler
 *
 * Handler for SIGINT.
 */
static void int_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
    struct thread_data *data = init_handler( sigcontext );
    HANDLE handle;

    if (p__wine_ctrl_routine)
    {
        if (!NtCreateThreadEx( &handle, THREAD_ALL_ACCESS, NULL, NtCurrentProcess(),
                               p__wine_ctrl_routine, 0 /* CTRL_C_EVENT */, 0, 0, 0, 0, NULL ))
            NtClose( handle );
    }
    leave_handler( data, sigcontext );
}


/**********************************************************************
 *		abrt_handler
 *
 * Handler for SIGABRT.
 */
static void abrt_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;

#ifdef __HAIKU__
    if (haiku_trace_segv())
    {
        printf("abrt_handler\n");
        printf("pKiUserExceptionDispatcher: %p\n", pKiUserExceptionDispatcher);
        printf("  thread: %" PRId32 "\n", find_thread(NULL));
        printf("  IP: %#" PRIx64 "\n", RIP_sig(sigcontext));
        printf("  SP: %#" PRIx64 "\n", RSP_sig(sigcontext));
        printf("  FP: %#" PRIx64 "\n", RBP_sig(sigcontext));
        printf("  address: %#" PRIx64 "\n", (uint64_t)(ULONG_PTR)siginfo->si_addr);
        fflush(stdout);
    }
#endif

    struct thread_data *data = init_handler( sigcontext );
    struct xcontext context;
    EXCEPTION_RECORD rec = { .ExceptionCode = EXCEPTION_WINE_ASSERTION,
                             .ExceptionFlags = EXCEPTION_NONCONTINUABLE,
                             .ExceptionAddress = (void *)RIP_sig(sigcontext) };

    save_context( data, &context, sigcontext );
    setup_raise_exception( data, sigcontext, &rec, &context );
}


/**********************************************************************
 *		quit_handler
 *
 * Handler for SIGQUIT.
 */
static void quit_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
    struct thread_data *data = init_handler( sigcontext );

    if (is_inside_syscall( data, RSP_sig(sigcontext) )) abort_thread( 0 );
    user_mode_abort_thread( 0, get_syscall_frame( data ));
}


/**********************************************************************
 *		usr1_handler
 *
 * Handler for SIGUSR1, used to signal a thread that it got suspended.
 */
static void usr1_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    ucontext_t *sigcontext = _sigcontext;
#ifdef __HAIKU__
    /* the %fs base the interrupted code had: the dispatcher switches it to the 32-bit TEB just before it returns to 32-bit
     * code, so a signal that lands after that (still on the kernel stack) must give it back, or the program goes on with
     * the Unix side's base and its next %fs read fails */
    unsigned long fs_entry = haiku_get_fs_base();
#endif
    struct thread_data *data = init_handler( sigcontext );

    if (!data->teb)
    {
        server_select( NULL, 0, SELECT_INTERRUPTIBLE, 0, NULL, NULL );
    }
    else if (is_inside_syscall( data, RSP_sig(sigcontext) ))
    {
        struct syscall_frame *frame = get_syscall_frame( data );
        ULONG64 saved_compaction = 0;
        I386_CONTEXT *wow_context;
        struct xcontext *context;

        context = (struct xcontext *)(((ULONG_PTR)RSP_sig(sigcontext) - 128 /* red zone */ - sizeof(*context)) & ~15);
        if ((char *)context < (char *)get_kernel_stack( data ))
        {
            ERR_(seh)( "kernel stack overflow.\n" );
            return;
        }
        context->c.ContextFlags = CONTEXT_FULL | CONTEXT_SEGMENTS | CONTEXT_EXCEPTION_REQUEST;
        if (frame->restore_flags & RESTORE_FLAGS_INCOMPLETE_FRAME_CONTEXT)
        {
            frame->restore_flags &= ~RESTORE_FLAGS_INCOMPLETE_FRAME_CONTEXT;
            frame->eflags = 0x200;
            fixup_frame_fpu_state( frame, sigcontext );
        }
        NtGetContextThread( GetCurrentThread(), &context->c );
        if (xstate_extended_features)
        {
            if (user_shared_data->XState.CompactionEnabled)
                frame->xstate.CompactionMask |= xstate_extended_features;
            context_init_xstate( &context->c, &frame->xstate );
            saved_compaction = frame->xstate.CompactionMask;
        }
        wait_suspend( &context->c );
        if (xstate_extended_features) frame->xstate.CompactionMask = saved_compaction;
        if (context->c.ContextFlags & 0x40)
        {
            /* xstate is updated directly in frame's xstate */
            context->c.ContextFlags &= ~0x40;
            frame->restore_flags |= 0x40;
        }
        if ((wow_context = get_cpu_area( data, IMAGE_FILE_MACHINE_I386 ))
             && (wow_context->ContextFlags & CONTEXT_I386_CONTROL) == CONTEXT_I386_CONTROL)
        {
            WOW64_CPURESERVED *cpu = data->teb->TlsSlots[WOW64_TLS_CPURESERVED];

            cpu->Flags |= WOW64_CPURESERVED_FLAG_RESET_STATE;
        }
        NtSetContextThread( GetCurrentThread(), &context->c );
#ifdef __HAIKU__
        if (fs_entry) haiku_set_fs_base( (void *)fs_entry );
#endif
    }
    else
    {
        struct xcontext context;

        save_context( data, &context, sigcontext );
        context.c.ContextFlags |= CONTEXT_EXCEPTION_REPORTING;
        if (is_wow64() && context.c.SegCs == cs64_sel) context.c.ContextFlags |= CONTEXT_EXCEPTION_ACTIVE;
        wait_suspend( &context.c );
        restore_context( data, &context, sigcontext );
    }
//#endif
}


#if defined(__APPLE__) || defined(__linux__)
/**********************************************************************
 *		sigsys_handler
 *
 * Handler for SIGSYS, signals that a non-existent system call was invoked.
 * On Mac, this is only called on macOS 14 Sonoma and later.
 */
static void sigsys_handler( int signal, siginfo_t *siginfo, void *_sigcontext )
{
    extern const void *__wine_syscall_dispatcher_prolog_end_ptr;
    ucontext_t *sigcontext = _sigcontext;
    struct thread_data *data = init_handler( sigcontext );
    struct syscall_frame *frame = get_syscall_frame( data );

    TRACE_(seh)("SIGSYS, rax %#lx, rip %#lx.\n", (long)RAX_sig(sigcontext), (long)RIP_sig(sigcontext));

#ifdef __linux__
    if (!syscall_dispatch_enabled)
    {
        prctl( PR_SET_SYSCALL_USER_DISPATCH, PR_SYS_DISPATCH_OFF, 0, 0, 0 );
        RIP_sig(sigcontext) -= 2;  /* retry the syscall */
        return;
    }
#endif

    frame->rip = RIP_sig(sigcontext) + 0xb;
    frame->rcx = RIP_sig(sigcontext);
    frame->eflags = EFL_sig(sigcontext);
    frame->restore_flags = 0;
    if (instrumentation_callback) frame->restore_flags |= RESTORE_FLAGS_INSTRUMENTATION;
    RCX_sig(sigcontext) = (ULONG_PTR)frame;
    R11_sig(sigcontext) = frame->eflags;
    if (EFL_sig(sigcontext) & 0x100)
    {
        EFL_sig(sigcontext) &= ~0x100;  /* clear single-step flag */
        frame->restore_flags |= CONTEXT_CONTROL;
    }
    RIP_sig(sigcontext) = (ULONG64)__wine_syscall_dispatcher_prolog_end_ptr;
}
#endif


/***********************************************************************
 *           ldt_set_entry
 */
void ldt_set_entry( WORD sel, LDT_ENTRY entry )
{
#ifdef linux
    struct modify_ldt_s ldt_info = { .entry_number = sel >> 3 };
    int ret;

    ldt_info.base_addr       = ldt_get_base( entry );
    ldt_info.limit           = entry.LimitLow | (entry.HighWord.Bits.LimitHi << 16);
    ldt_info.seg_32bit       = entry.HighWord.Bits.Default_Big;
    ldt_info.contents        = (entry.HighWord.Bits.Type >> 2) & 3;
    ldt_info.read_exec_only  = !(entry.HighWord.Bits.Type & 2);
    ldt_info.limit_in_pages  = entry.HighWord.Bits.Granularity;
    ldt_info.seg_not_present = !entry.HighWord.Bits.Pres;
    ldt_info.usable          = entry.HighWord.Bits.Sys;
    if ((ret = modify_ldt( &ldt_info ))) ERR( "modify_ldt failed %d\n", ret );
#elif defined(__APPLE__)
    if (i386_set_ldt(sel >> 3, (union ldt_entry *)&entry, 1) < 0) perror("i386_set_ldt");
#elif defined(__FreeBSD__)
    struct i386_ldt_args p;
    p.start = sel >> 3;
    p.descs = (struct user_segment_descriptor *)&entry;
    p.num   = 1;
    if (sysarch(I386_SET_LDT, &p) == -1)
    {
        perror("i386_set_ldt");
        exit(1);
    }
#elif defined(__HAIKU__)
    struct haiku_ldt_entry haiku_entry = { sel >> 3, { 0, 0 } };

    if (haiku_fs_mode != 3)
    {
        fprintf( stderr, "No LDT support in this Haiku kernel\n" );
        exit(1);
    }
    /* (the kernel takes only 32-bit data segments, and empty entries: a program asking for another kind gets none) */
    memcpy( haiku_entry.descriptor, &entry, sizeof(haiku_entry.descriptor) );
    if (_kern_generic_syscall( THREAD_SYSCALLS, HAIKU_THREAD_SET_LDT_ENTRY, &haiku_entry, sizeof(haiku_entry) ))
        ERR( "the kernel refused LDT entry %04x\n", sel );
#else
    fprintf( stderr, "No LDT support on this platform\n" );
    exit(1);
#endif
}


/**********************************************************************
 *           get_thread_ldt_entry
 */
NTSTATUS get_thread_ldt_entry( HANDLE handle, THREAD_DESCRIPTOR_INFORMATION *info, ULONG len )
{
    THREAD_BASIC_INFORMATION tbi;
    NTSTATUS status;

    if (len != sizeof(*info)) return STATUS_INFO_LENGTH_MISMATCH;
    if (info->Selector >> 16) return STATUS_UNSUCCESSFUL;
    if (is_gdt_sel( info->Selector )) return STATUS_UNSUCCESSFUL;

    if (handle != GetCurrentThread())
    {
        status = NtQueryInformationThread( handle, ThreadBasicInformation, &tbi, sizeof(tbi), NULL );
        if (status) return status;
    }
    else
    {
        TEB *teb = NtCurrentTeb();
        if (!teb) return STATUS_ACCESS_DENIED;
        tbi.ClientId = teb->ClientId;
    }
    return ldt_get_entry( info->Selector, tbi.ClientId, &info->Entry );
}


/**********************************************************************
 *		signal_alloc_thread
 */
NTSTATUS signal_alloc_thread( TEB *teb )
{
    struct amd64_thread_data *thread_data = (struct amd64_thread_data *)&teb->GdiTebBatch;
    WOW_TEB *wow_teb = get_wow_teb( teb );

    if (wow_teb)
    {
#ifdef __HAIKU__
        thread_data->fs = 0;    /* without the kernel's LDT support %fs is never loaded here (see haiku_set_fs_base) */
        if (haiku_fs_mode == 3)
        {
            thread_data->fs = ldt_alloc_entry( ldt_make_fs32_entry( wow_teb ));
            if (!thread_data->fs) return STATUS_TOO_MANY_THREADS;
        }
#else
        if (!fs32_sel)
        {
            thread_data->fs = ldt_alloc_entry( ldt_make_fs32_entry( wow_teb ));
            if (!thread_data->fs) return STATUS_TOO_MANY_THREADS;
        }
        else thread_data->fs = fs32_sel;
#endif
    }
    thread_data->frame_size = frame_size;
    return STATUS_SUCCESS;
}


/**********************************************************************
 *		signal_free_thread
 */
void signal_free_thread( TEB *teb )
{
    struct amd64_thread_data *thread_data = (struct amd64_thread_data *)&teb->GdiTebBatch;

    if (teb->WowTebOffset && !fs32_sel && thread_data->fs) ldt_free_entry( thread_data->fs );
}


/**********************************************************************
 *		signal_disable_syscall_dispatch
 */
void signal_disable_syscall_dispatch(void)
{
    if (InterlockedExchange( &syscall_dispatch_enabled, FALSE )) TRACE_(seh)( "disabled\n" );
}

#ifdef __APPLE__
/**********************************************************************
 *		mac_thread_gsbase
 */
static void *mac_thread_gsbase(void)
{
    struct thread_identifier_info tiinfo;
    unsigned int info_count = THREAD_IDENTIFIER_INFO_COUNT;

    mach_port_t self = mach_thread_self();
    kern_return_t kr = thread_info(self, THREAD_IDENTIFIER_INFO, (thread_info_t) &tiinfo, &info_count);
    mach_port_deallocate(mach_task_self(), self);

    if (kr == KERN_SUCCESS) return (void*)tiinfo.thread_handle;
    return NULL;
}
#endif

#ifdef __linux__
static uintptr_t libc_addr, libc_size;

static int libc_addr_cb( struct dl_phdr_info *info, size_t info_size, void *arg )
{
    uintptr_t restorer_addr = (uintptr_t)arg;
    uintptr_t size = 0;

    for (unsigned int i = 0; i < info->dlpi_phnum; ++i)
        size = max( size, info->dlpi_phdr[i].p_vaddr + info->dlpi_phdr[i].p_memsz );

    if (restorer_addr < info->dlpi_addr || restorer_addr >= info->dlpi_addr + size)
        return 0;

    libc_addr = info->dlpi_addr;
    libc_size = size;
    TRACE_(seh)( "found signal trampoline in %s\n", info->dlpi_name);
    return 1;
}
#endif

/**********************************************************************
 *		signal_init_process
 */
void signal_init_process( TEB *teb )
{
    struct sigaction sig_act;
    WOW_TEB *wow_teb = get_wow_teb( teb );
    void *ptr;

    if (user_shared_data->XState.Size) xstate_size = user_shared_data->XState.Size - sizeof(XSAVE_FORMAT);
    frame_size = offsetof( struct syscall_frame, xstate ) + xstate_size;
    xstate_extended_features = user_shared_data->XState.EnabledFeatures & ~(UINT64)3;

    /* sneak in a syscall dispatcher pointer at a fixed address (7ffe1000) */
    ptr = (char *)user_shared_data + page_size;
    anon_mmap_fixed( ptr, page_size, PROT_READ | PROT_WRITE, 0 );
    *(void **)ptr = __wine_syscall_dispatcher;

    __asm__( "movw %%cs,%0" : "=m" (cs64_sel) );
    __asm__( "movw %%ss,%0" : "=m" (ds64_sel) );
#ifdef __HAIKU__
    haiku_init_int3();
#endif

    if (wow_teb)
    {
#ifdef __linux__
        cs32_sel = 0x23;
        fs32_sel = alloc_fs_sel( -1, wow_teb );
#elif defined(__APPLE__)
        cs32_sel = ldt_alloc_entry( ldt_make_cs32_entry() );
#elif defined(__FreeBSD__)
        cs32_sel = GSEL(GUCODE32_SEL, SEL_UPL);
#elif defined(__HAIKU__)
        cs32_sel = 0x1b;  /* USER32_CODE_SELECTOR */
        if (!haiku_init_fs_base())
        {
            if (haiku_fs_no_ldt)
                fprintf( stderr, "wine: this kernel has no local descriptor table for 32-bit code yet, so 32-bit programs "
                         "are disabled (update the system)\n" );
            else if (haiku_fs_no_hook)
                fprintf( stderr, "wine: the wine_compat add-on is loaded but does not support this kernel (it could not "
                         "install its signal hook), so 32-bit programs are disabled\n" );
            else
                fprintf( stderr, "wine: 32-bit programs need the wine_compat kernel add-on (or a kernel with support of its own, such as a current RenkuOS)\n" );
            exit( 1 );
        }
#endif
    }

    alloc_syscall_frame( (frame_size + 63) & ~63 );
    signal_alloc_thread( teb );

    sig_act.sa_mask = server_block_set;
    sig_act.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;

    sig_act.sa_sigaction = int_handler;
    if (sigaction( SIGINT, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = fpe_handler;
    if (sigaction( SIGFPE, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = abrt_handler;
    if (sigaction( SIGABRT, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = quit_handler;
    if (sigaction( SIGQUIT, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = usr1_handler;
    if (sigaction( SIGUSR1, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = trap_handler;
    if (sigaction( SIGTRAP, &sig_act, NULL ) == -1) goto error;
    sig_act.sa_sigaction = segv_handler;
    if (sigaction( SIGSEGV, &sig_act, NULL ) == -1) goto error;
    if (sigaction( SIGILL, &sig_act, NULL ) == -1) goto error;
    if (sigaction( SIGBUS, &sig_act, NULL ) == -1) goto error;
#if defined(__APPLE__) || defined(__linux__)
    sig_act.sa_sigaction = sigsys_handler;
    if (sigaction( SIGSYS, &sig_act, NULL ) == -1) goto error;
#endif

#ifdef __linux__
    if (syscall_dispatch_enabled)
    {
        struct sigaction act;

        if (sigaction( SIGSYS, NULL, &act ) == -1)
        {
            WARN_(seh)( "failed to retrieve signal restorer trampoline\n" );
            syscall_dispatch_enabled = FALSE;
        }
        else if (!dl_iterate_phdr( libc_addr_cb, act.sa_restorer ))
        {
            WARN_(seh)( "could not find library containing signal restorer trampoline\n" );
            syscall_dispatch_enabled = FALSE;
        }
    }
#endif

    return;

 error:
    perror("sigaction");
    exit(1);
}


/***********************************************************************
 *           init_syscall_frame
 */
void init_syscall_frame( LPTHREAD_START_ROUTINE entry, void *arg, TEB *teb )
{
    struct thread_data *data = get_thread_data();
    struct syscall_frame *frame = get_syscall_frame( data );
    struct amd64_thread_data *thread_data = amd64_thread_data( data );
    CONTEXT *ctx, context = { 0 };
    I386_CONTEXT *wow_context;
    void *callback;

    assert( thread_data->frame_size == frame_size );
    thread_data->instrumentation_callback = &instrumentation_callback;

#if defined __linux__
    arch_prctl( ARCH_SET_GS, teb );
    if (fs32_sel)
    {
        arch_prctl( ARCH_GET_FS, &thread_data->pthread_teb );
        alloc_fs_sel( fs32_sel >> 3, get_wow_teb( teb ));
    }
    if (syscall_dispatch_enabled && prctl( PR_SET_SYSCALL_USER_DISPATCH, PR_SYS_DISPATCH_ON,
                                           libc_addr, libc_size, &thread_data->syscall_dispatch ) < 0)
        WARN_(seh)( "could not enable syscall user dispatch\n" );
#elif defined (__FreeBSD__) || defined (__FreeBSD_kernel__)
    amd64_set_gsbase( teb );
    amd64_get_fsbase( &thread_data->pthread_teb );
#elif defined(__NetBSD__)
    sysarch( X86_64_SET_GSBASE, &teb );
#elif defined (__APPLE__)
    thread_data->pthread_teb = mac_thread_gsbase();
#elif defined (__HAIKU__)
    _kern_generic_syscall(THREAD_SYSCALLS, THREAD_SET_GS_BASE, &teb, sizeof(teb));
    if (haiku_fs_mode && get_wow_teb( teb ))
    {
        __asm__( "movq %%fs:0,%0" : "=r" (thread_data->pthread_teb) );  /* Haiku's thread storage points at itself */
        /* (with the kernel's LDT support the dispatchers load the thread's selector instead) */
        if (haiku_fs_mode != 3) thread_data->wow_fs_base = get_wow_teb( teb );
    }
#else
# error Please define setting %gs for your architecture
#endif

    context.ContextFlags = CONTEXT_ALL | CONTEXT_EXCEPTION_REPORTING | CONTEXT_EXCEPTION_ACTIVE;
    context.Rcx    = (ULONG_PTR)entry;
    context.Rdx    = (ULONG_PTR)arg;
    context.Rsp    = (ULONG_PTR)teb->Tib.StackBase - 0x28;
    context.Rip    = (ULONG_PTR)pRtlUserThreadStart;
    context.SegCs  = cs64_sel;
    context.SegDs  = ds64_sel;
    context.SegEs  = ds64_sel;
    context.SegFs  = thread_data->fs;
    context.SegGs  = ds64_sel;
    context.SegSs  = ds64_sel;
    context.EFlags = 0x200;
    context.FltSave.ControlWord = 0x27f;
    context.FltSave.MxCsr = context.MxCsr = 0x1f80;

    if ((wow_context = get_cpu_area( data, IMAGE_FILE_MACHINE_I386 )))
    {
        wow_context->ContextFlags = CONTEXT_I386_ALL;
        wow_context->Eax = (ULONG_PTR)entry;
        wow_context->Ebx = (arg == peb ? (ULONG_PTR)wow_peb : (ULONG_PTR)arg);
        wow_context->Esp = get_wow_teb( teb )->Tib.StackBase - 16;
        wow_context->Eip = pLdrSystemDllInitBlock->pRtlUserThreadStart;
        wow_context->SegCs = cs32_sel;
        wow_context->SegDs = ds64_sel;
        wow_context->SegEs = ds64_sel;
        wow_context->SegFs = thread_data->fs;
        wow_context->SegGs = ds64_sel;
        wow_context->SegSs = ds64_sel;
        wow_context->EFlags = 0x202;
        wow_context->FloatSave.ControlWord = context.FltSave.ControlWord;
        *(XSAVE_FORMAT *)wow_context->ExtendedRegisters = context.FltSave;
    }

    if (data->suspend) wait_suspend( &context );

    ctx = (CONTEXT *)((ULONG_PTR)context.Rsp & ~15) - 1;
    *ctx = context;
    ctx->ContextFlags = CONTEXT_FULL;
    memset( &frame->xstate, 0, sizeof(frame->xstate) );
    if (user_shared_data->XState.CompactionEnabled)
        frame->xstate.CompactionMask = 0x8000000000000000 | user_shared_data->XState.EnabledFeatures;
    signal_set_full_context( ctx );

    frame->cs  = cs64_sel;
    frame->ss  = ds64_sel;
    frame->rsp = (ULONG64)ctx - 8;
    frame->rip = (ULONG64)pLdrInitializeThunk;
    frame->rcx = (ULONG64)ctx;
    if ((callback = instrumentation_callback))
    {
        frame->r10 = frame->rip;
        frame->rip = (ULONG64)callback;
    }

    pthread_sigmask( SIG_UNBLOCK, &server_block_set, NULL );
}


/***********************************************************************
 *           signal_start_thread
 */
__ASM_GLOBAL_FUNC( signal_start_thread,
                   "subq $0x38,%rsp\n\t"
                   __ASM_CFI(".cfi_adjust_cfa_offset 0x38\n\t")
                   "movq %rbp,0x30(%rsp)\n\t"
                   __ASM_CFI(".cfi_rel_offset %rbp,0x30\n\t")
                   "leaq 0x30(%rsp),%rbp\n\t"
                   __ASM_CFI(".cfi_def_cfa_register %rbp\n\t")
                   "movq %rbx,-0x08(%rbp)\n\t"
                   __ASM_CFI(".cfi_rel_offset %rbx,-0x08\n\t")
                   "movq %r12,-0x10(%rbp)\n\t"
                   __ASM_CFI(".cfi_rel_offset %r12,-0x10\n\t")
                   "movq %r13,-0x18(%rbp)\n\t"
                   __ASM_CFI(".cfi_rel_offset %r13,-0x18\n\t")
                   "movq %r14,-0x20(%rbp)\n\t"
                   __ASM_CFI(".cfi_rel_offset %r14,-0x20\n\t")
                   "movq %r15,-0x28(%rbp)\n\t"
                   __ASM_CFI(".cfi_rel_offset %r15,-0x28\n\t")
                   "leaq 0x10(%rbp),%r9\n\t"       /* syscall_cfa */
                   /* set syscall frame */
                   "movq 0x378(%rdx),%r8\n\t"      /* thread_data->syscall_frame */
                   "orq %r8,%r8\n\t"
                   "jnz 1f\n\t"
                   "movq %rsp,%r8\n\t"
                   "subq 0x328(%rdx),%r8\n\t"      /* amd64_thread_data()->frame_size */
                   "andq $~63,%r8\n\t"
                   "movq %r8,0x378(%rdx)\n"        /* thread_data->syscall_frame */
                   "1:\tmovq $0,0xa0(%r8)\n\t"     /* frame->prev_frame */
                   "movq %r9,0xa8(%r8)\n\t"        /* frame->syscall_cfa */
                   "movl $0,0xb4(%r8)\n\t"         /* frame->restore_flags */
                   "stmxcsr 0x33c(%rdx)\n\t"       /* amd64_thread_data()->mxcsr */
                   /* switch to kernel stack */
                   "movq %r8,%rsp\n\t"
                   "movq %rdx,%r13\n\t"            /* teb */
                   "call " __ASM_NAME("init_syscall_frame") "\n\t"
                   "movq %rsp,%rcx\n\t"            /* frame */
                   "jmp " __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_return") )


/***********************************************************************
 *           __wine_syscall_dispatcher
 */
__ASM_GLOBAL_FUNC( __wine_syscall_dispatcher,
                   __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_gs_load") ":\n\t"
                   "movq %gs:0x378,%rcx\n\t"       /* thread_data->syscall_frame */
                   "popq 0x70(%rcx)\n\t"           /* frame->rip */
                   __ASM_CFI(".cfi_adjust_cfa_offset -8\n\t")
                   __ASM_CFI_REG_IS_AT2(rip, rcx, 0xf0,0x00)
                   "pushfq\n\t"
                   __ASM_CFI(".cfi_adjust_cfa_offset 8\n\t")
                   "popq 0x80(%rcx)\n\t"
                   __ASM_CFI(".cfi_adjust_cfa_offset -8\n\t")
                   "movl $0,0xb4(%rcx)\n\t"        /* frame->restore_flags */
                   __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_prolog_end") ":\n\t"
                   "movq %rbx,0x08(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT1(rbx, rcx, 0x08)
                   "movq %rdx,0x18(%rcx)\n\t"
                   "movq %rsi,0x20(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT1(rsi, rcx, 0x20)
                   "movq %rdi,0x28(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT1(rdi, rcx, 0x28)
                   "movq %r12,0x50(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT2(r12, rcx, 0xd0, 0x00)
                   "movq %r13,0x58(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT2(r13, rcx, 0xd8, 0x00)
                   "movq %r14,0x60(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT2(r14, rcx, 0xe0, 0x00)
                   "movq %r15,0x68(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT2(r15, rcx, 0xe8, 0x00)
                   "movw %cs,0x78(%rcx)\n\t"
                   "movq %rsp,0x88(%rcx)\n\t"
                   __ASM_CFI_CFA_IS_AT2(rcx, 0x88, 0x01)
                   "movw %ss,0x90(%rcx)\n\t"
                   "movq %rbp,0x98(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT2(rbp, rcx, 0x98, 0x01)
                   "movq %gs:0x30,%r13\n\t"        /* teb */
                   "movl %eax,0xb0(%rcx)\n\t"      /* frame->syscall_id */
                   /* Legends of Runeterra hooks the first system call return instruction, and
                    * depends on us returning to it. Adjust the return address accordingly. */
                   "subq $0xb,0x70(%rcx)\n\t"
                   "cmpb $0,0x7ffe0285\n\t"        /* user_shared_data->ProcessorFeatures[PF_XSAVE_ENABLED] */
                   "jz 2f\n\t"
                   "movl 0x7ffe03d8,%eax\n\t"      /* user_shared_data->XState.EnabledFeatures */
                   "xorl %edx,%edx\n\t"
                   "andl $7,%eax\n\t"
                   "xorq %rbp,%rbp\n\t"
                   "movq %rbp,0x2c0(%rcx)\n\t"
                   "movq %rbp,0x2c8(%rcx)\n\t"
                   "movq %rbp,0x2d0(%rcx)\n\t"
                   "testl $2,0x7ffe03ec\n\t"       /* user_shared_data->XState.CompactionEnabled */
                   "jz 1f\n\t"
                   "movq %rbp,0x2d8(%rcx)\n\t"
                   "movq %rbp,0x2e0(%rcx)\n\t"
                   "movq %rbp,0x2e8(%rcx)\n\t"
                   "movq %rbp,0x2f0(%rcx)\n\t"
                   "movq %rbp,0x2f8(%rcx)\n\t"
                   /* The xsavec instruction is not supported by
                    * binutils < 2.25. */
                   ".byte 0x48, 0x0f, 0xc7, 0xa1, 0xc0, 0x00, 0x00, 0x00\n\t" /* xsavec64 0xc0(%rcx) */
                   "stmxcsr 0xd8(%rcx)\n\t"        /* frame->xsave.MxCsr */
                   "jmp 3f\n"
                   "1:\txsave64 0xc0(%rcx)\n\t"
                   "jmp 3f\n"
                   "2:\tfxsave64 0xc0(%rcx)\n"
                   "3:\tleaq 0x98(%rcx),%rbp\n\t"
                   __ASM_CFI_CFA_IS_AT1(rbp, 0x70)
                   __ASM_CFI_REG_IS_AT1(rip, rbp, 0x58)
                   __ASM_CFI_REG_IS_AT2(rbx, rbp, 0xf0, 0x7e)
                   __ASM_CFI_REG_IS_AT2(rsi, rbp, 0x88, 0x7f)
                   __ASM_CFI_REG_IS_AT2(rdi, rbp, 0x90, 0x7f)
                   __ASM_CFI_REG_IS_AT2(r12, rbp, 0xb8, 0x7f)
                   __ASM_CFI_REG_IS_AT1(r13, rbp, 0x40)
                   __ASM_CFI_REG_IS_AT1(r14, rbp, 0x48)
                   __ASM_CFI_REG_IS_AT1(r15, rbp, 0x50)
                   __ASM_CFI_REG_IS_AT1(rbp, rbp, 0x00)
                   "leaq 0x28(%rsp),%r15\n\t"      /* 5th argument */
                   /* switch to kernel stack */
                   "movq %rcx,%rsp\n\t"
                   /* we're now on the kernel stack, stitch unwind info with previous frame */
                   __ASM_CFI_CFA_IS_AT1(rbp, 0x10) /* frame->syscall_cfa */
                   __ASM_CFI(".cfi_offset %rip,-0x08\n\t")
                   __ASM_CFI(".cfi_offset %rbp,-0x10\n\t")
                   __ASM_CFI(".cfi_offset %rbx,-0x18\n\t")
                   __ASM_CFI(".cfi_offset %r12,-0x20\n\t")
                   __ASM_CFI(".cfi_offset %r13,-0x28\n\t")
                   __ASM_CFI(".cfi_offset %r14,-0x30\n\t")
                   __ASM_CFI(".cfi_offset %r15,-0x38\n\t")
                   __ASM_CFI(".cfi_undefined %rdi\n\t")
                   __ASM_CFI(".cfi_undefined %rsi\n\t")
                   /* When on the kernel stack, use %r13 instead of %gs to access the TEB.
                    * (on macOS, signal handlers set gsbase to pthread_teb when on the kernel stack).
                    */
#ifdef __linux__
                   "movb $0,0x340(%r13)\n\t"       /* amd64_thread_data()->syscall_dispatch */
                   "movq 0x320(%r13),%rsi\n\t"     /* amd64_thread_data()->pthread_teb */
                   "testq %rsi,%rsi\n\t"
                   "jz 2f\n\t"
                   "cmpb $0,0x7ffe028a\n\t"        /* user_shared_data->ProcessorFeatures[PF_RDWRFSGSBASE_AVAILABLE] */
                   "jz 1f\n\t"
                   "wrfsbase %rsi\n\t"
                   "jmp 2f\n"
                   "1:\tmov $0x1002,%edi\n\t"      /* ARCH_SET_FS */
                   "mov $158,%eax\n\t"             /* SYS_arch_prctl */
                   "syscall\n\t"
                   "leaq -0x98(%rbp),%rcx\n"
                   "2:\n\t"
#elif defined(__FreeBSD__)
                   "movq 0x320(%r13),%rsi\n\t"     /* amd64_thread_data()->pthread_teb */
                   "testq %rsi,%rsi\n\t"
                   "jz 2f\n\t"
                   "cmpb $0,0x7ffe028a\n\t"        /* user_shared_data->ProcessorFeatures[PF_RDWRFSGSBASE_AVAILABLE] */
                   "jz 1f\n\t"
                   "wrfsbase %rsi\n\t"
                   "jmp 2f\n"
                   "1:\n\t"
                   "pushq %r8\n\t"
                   "pushq %r9\n\t"
                   "pushq %r10\n\t"
                   "pushq %r11\n\t"
                   "movq $0xa5,%rax\n\t"           /* sysarch */
                   "movq $0x81,%rdi\n\t"           /* AMD64_SET_FSBASE */
                   "syscall\n\t"
                   "popq %r11\n\t"
                   "popq %r10\n\t"
                   "popq %r9\n\t"
                   "popq %r8\n\t"
                   "leaq -0x98(%rbp),%rcx\n"
                   "2:\n\t"
#elif defined(__HAIKU__)
                   "movq 0x320(%r13),%rdi\n\t"     /* amd64_thread_data()->pthread_teb */
                   "testq %rdi,%rdi\n\t"
                   "jz 2f\n\t"
                   "call " __ASM_NAME("haiku_set_fs_base_regs") "\n"
                   "2:\n\t"
#elif defined __APPLE__
                   "movq 0x320(%r13),%rdi\n\t"     /* amd64_thread_data()->pthread_teb */
                   "xorl %esi,%esi\n\t"
                   "movl $0x3000003,%eax\n\t"      /* _thread_set_tsd_base */
                   "syscall\n\t"
                   "leaq -0x98(%rbp),%rcx\n"
#endif
                   "ldmxcsr 0x33c(%r13)\n\t"       /* amd64_thread_data()->mxcsr */
                   "movl 0xb0(%rcx),%eax\n\t"      /* frame->syscall_id */
                   "movq 0x18(%rcx),%r11\n\t"      /* 2nd argument */
                   "movl %eax,%ebx\n\t"
                   "shrl $8,%ebx\n\t"
                   "andl $0x30,%ebx\n\t"           /* syscall table number */
                   "movq 0x370(%r13),%rcx\n\t"     /* thread_data->syscall_table */
                   "leaq (%rcx,%rbx,2),%rbx\n\t"
                   "andl $0xfff,%eax\n\t"          /* syscall number */
                   "cmpq 16(%rbx),%rax\n\t"        /* table->ServiceLimit */
                   "jae " __ASM_LOCAL_LABEL("bad_syscall") "\n\t"
                   "movq (%rbx),%rcx\n\t"          /* table->ServiceTable */
                   "movq (%rcx,%rax,8),%r12\n\t"
                   "movq 24(%rbx),%rcx\n\t"        /* table->ArgumentTable */
                   "movzbl (%rcx,%rax),%ecx\n\t"
                   "subq $0x30,%rcx\n\t"
                   "jbe 1f\n\t"
                   "subq %rcx,%rsp\n\t"
                   "shrq $3,%rcx\n\t"
                   "andq $~15,%rsp\n\t"
                   "movq %rsp,%rdi\n\t"
                   "leaq 16(%r15),%rsi\n\t"        /* 7th argument */
                   "cld\n\t"
                   "rep; movsq\n"
                   "1:\ttestl $1,0x380(%r13)\n\t"  /* thread_data->syscall_trace */
                   "jnz " __ASM_LOCAL_LABEL("trace_syscall") "\n\t"
                   "movq %r10,%rdi\n\t"            /* 1st argument */
                   "movq %r11,%rsi\n\t"            /* 2nd argument */
                   "movq %r8,%rdx\n\t"             /* 3rd argument */
                   "movq %r9,%rcx\n\t"             /* 4th argument */
                   "movq (%r15),%r8\n\t"           /* 5th argument */
                   "movq 8(%r15),%r9\n\t"          /* 6th argument */
                   "callq *%r12\n\t"
                   "leaq -0x98(%rbp),%rcx\n\t"
                   __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_return") ":\n\t"
#ifdef __HAIKU__
                   "movq 0x348(%r13),%rdi\n\t"     /* amd64_thread_data()->wow_fs_base */
                   "testq %rdi,%rdi\n\t"
                   "jz 1f\n\t"
                   "call " __ASM_NAME("haiku_set_fs_base_regs") "\n"
                   "1:\n\t"
#endif
                   /* push rbp-based kernel stack cfi */
                   __ASM_CFI(".cfi_remember_state\n\t")
                   __ASM_CFI_CFA_IS_AT2(rcx, 0xa8, 0x01) /* frame->syscall_cfa */
                   "leaq 0x70(%rcx),%rsp\n\t"      /* %rsp > frame means no longer inside syscall */
#if defined(__linux__) || defined(__FreeBSD__) || defined(__HAIKU__)
                   "movb $1,0x340(%r13)\n\t"       /* amd64_thread_data()->syscall_dispatch */
                   "movw 0x338(%r13),%dx\n"        /* amd64_thread_data()->fs */
                   "testw %dx,%dx\n\t"
                   "jz 1f\n\t"
                   "movw %dx,%fs\n"
# ifdef __FreeBSD__
                   /* reset %ss (after sysret) for AMD */
                   "movw $0x3b,%dx\n\t"           /* GSEL(GUDATA_SEL, SEL_UPL) */
                   "movw %dx,%ss\n\t"
# endif
                   "1:\n\t"
#elif defined __APPLE__
                   "movq %rax,%r8\n\t"
                   "movq %rcx,%rdx\n\t"
                   "movq %r13,%rdi\n\t"            /* teb */
                   "xorl %esi,%esi\n\t"
                   "movl $0x3000003,%eax\n\t"      /* _thread_set_tsd_base */
                   "syscall\n\t"
                   "movq %rdx,%rcx\n\t"
                   "movq %r8,%rax\n\t"
#endif
                   "movl 0xb4(%rcx),%edx\n\t"      /* frame->restore_flags */
                   "testl $0x48,%edx\n\t"          /* CONTEXT_FLOATING_POINT | CONTEXT_XSTATE */
                   "jnz 2f\n\t"
                   "ldmxcsr 0xd8(%rcx)\n\t"        /* frame->xsave.MxCsr */
                   "movaps 0x1c0(%rcx),%xmm6\n\t"
                   "movaps 0x1d0(%rcx),%xmm7\n\t"
                   "movaps 0x1e0(%rcx),%xmm8\n\t"
                   "movaps 0x1f0(%rcx),%xmm9\n\t"
                   "movaps 0x200(%rcx),%xmm10\n\t"
                   "movaps 0x210(%rcx),%xmm11\n\t"
                   "movaps 0x220(%rcx),%xmm12\n\t"
                   "movaps 0x230(%rcx),%xmm13\n\t"
                   "movaps 0x240(%rcx),%xmm14\n\t"
                   "movaps 0x250(%rcx),%xmm15\n\t"
                   "jmp 4f\n"
                   "2:\tcmpb $0,0x7ffe0285\n\t"    /* user_shared_data->ProcessorFeatures[PF_XSAVE_ENABLED] */
                   "jz 3f\n\t"
                   "movq %rax,%r11\n\t"
                   "movl 0x7ffe03d8,%eax\n\t"      /* user_shared_data->XState.EnabledFeatures */
                   "movl 0x7ffe03dc,%edx\n\t"
                   "xrstor64 0xc0(%rcx)\n\t"
                   "movq %r11,%rax\n\t"
                   "movl 0xb4(%rcx),%edx\n\t"      /* frame->restore_flags */
                   "jmp 4f\n"
                   "3:\tfxrstor64 0xc0(%rcx)\n"
                   "4:\tmovq 0x98(%rcx),%rbp\n\t"
                   "movq 0x68(%rcx),%r15\n\t"
                   "movq 0x60(%rcx),%r14\n\t"
                   "movq 0x58(%rcx),%r13\n\t"
                   "movq 0x50(%rcx),%r12\n\t"
                   "movq 0x80(%rcx),%r11\n\t"      /* frame->eflags */
                   "movq 0x28(%rcx),%rdi\n\t"
                   "movq 0x20(%rcx),%rsi\n\t"
                   "movq 0x08(%rcx),%rbx\n\t"
                   "testl $0x10000,%edx\n\t"       /* RESTORE_FLAGS_INSTRUMENTATION */
                   "jnz 2f\n\t"
                   "3:\ttestl $0x3,%edx\n\t"       /* CONTEXT_CONTROL | CONTEXT_INTEGER */
                   "jnz 1f\n\t"

                   /* switch to user stack */
                   "movq 0x88(%rcx),%rsp\n\t"
                   /* push rcx-based kernel stack cfi */
                   __ASM_CFI(".cfi_remember_state\n\t")
                   __ASM_CFI(".cfi_def_cfa %rsp, 0\n\t")
                   __ASM_CFI_REG_IS_AT2(rip, rcx, 0xf0, 0x00)
                   __ASM_CFI(".cfi_same_value %rbp\n\t")
                   __ASM_CFI(".cfi_same_value %rbx\n\t")
                   __ASM_CFI(".cfi_same_value %r12\n\t")
                   __ASM_CFI(".cfi_same_value %r13\n\t")
                   __ASM_CFI(".cfi_same_value %r14\n\t")
                   __ASM_CFI(".cfi_same_value %r15\n\t")
                   __ASM_CFI(".cfi_same_value %rdi\n\t")
                   __ASM_CFI(".cfi_same_value %rsi\n\t")
                   "movq 0x70(%rcx),%rcx\n\t"      /* frame->rip */
                   __ASM_CFI(".cfi_register rip, rcx\n\t")
                   "pushq %r11\n\t"
                   __ASM_CFI(".cfi_adjust_cfa_offset 8\n\t")
                   "popfq\n\t"
                   __ASM_CFI(".cfi_adjust_cfa_offset -8\n\t")
                   "pushq %rcx\n\t"
                   __ASM_CFI(".cfi_adjust_cfa_offset 8\n\t")
                   "ret\n\t"
                   /* pop rcx-based kernel stack cfi */
                   __ASM_CFI(".cfi_restore_state\n")

                   "1:\ttestl $0x2,%edx\n\t"       /* CONTEXT_INTEGER */
                   "jnz 1f\n\t"
                   /* CONTEXT_CONTROL */
                   "movq (%rsp),%rcx\n\t"          /* frame->rip */
                   "pushq %r11\n\t"
                   /* make sure that if trap flag is set the trap happens on the first instruction after iret */
                   "andq $~0x4000,(%rsp)\n\t" /* make sure NT flag is not set, or iretq will fault */
                   "popfq\n\t"
                   "iretq\n"
                   /* CONTEXT_INTEGER */
                   "1:\tmovq 0x00(%rcx),%rax\n\t"
                   "movq 0x18(%rcx),%rdx\n\t"
                   "movq 0x30(%rcx),%r8\n\t"
                   "movq 0x38(%rcx),%r9\n\t"
                   "movq 0x40(%rcx),%r10\n\t"
                   "movq 0x48(%rcx),%r11\n\t"
                   "movq 0x10(%rcx),%rcx\n\t"
                   "pushfq\n\t"
                   "andq $~0x4000,(%rsp)\n\t" /* make sure NT flag is not set, or iretq will fault */
                   "popfq\n\t"
                   "iretq\n"
                   /* RESTORE_FLAGS_INSTRUMENTATION */
                   "2:\tmovq %gs:0x330,%r10\n\t"  /* amd64_thread_data()->instrumentation_callback */
                   "movq (%r10),%r10\n\t"
                   "test %r10,%r10\n\t"
                   "jz 3b\n\t"
                   "testl $0x2,%edx\n\t"          /* CONTEXT_INTEGER */
                   "jnz 1b\n\t"
                   "xchgq %r10,(%rsp)\n\t"
                   "pushq %r11\n\t"
                   /* make sure that if trap flag is set the trap happens on the first instruction after iret */
                   "andq $~0x4000,(%rsp)\n\t" /* make sure NT flag is not set, or iretq will fault */
                   "popfq\n\t"
                   "iretq\n"

                   /* pop rbp-based kernel stack cfi */
                   __ASM_CFI("\t.cfi_restore_state\n")
                   __ASM_LOCAL_LABEL("trace_syscall") ":\n\t"
                   "pushq 8(%r15)\n\t"             /* 6th argument */
                   "pushq (%r15)\n\t"              /* 5th argument */
                   "pushq %r9\n\t"                 /* 4th argument */
                   "pushq %r8\n\t"                 /* 3rd argument */
                   "pushq %r11\n\t"                /* 2nd argument */
                   "pushq %r10\n\t"                /* 1st argument */
                   "movl 0x18(%rbp),%edi\n\t"      /* frame->syscall_id */
                   "movl %edi,%eax\n\t"
                   "andl $0xfff,%eax\n\t"          /* syscall number */
                   "movq 24(%rbx),%rcx\n\t"        /* table->ArgumentTable */
                   "movzbl (%rcx,%rax),%edx\n\t"   /* len */
                   "movq %rsp,%rsi\n\t"            /* args */
                   "call " __ASM_NAME("trace_syscall") "\n\t"
                   "popq %rdi\n\t"                 /* 1st argument */
                   "popq %rsi\n\t"                 /* 2nd argument */
                   "popq %rdx\n\t"                 /* 3rd argument */
                   "popq %rcx\n\t"                 /* 4th argument */
                   "popq %r8\n\t"                  /* 5th argument */
                   "popq %r9\n\t"                  /* 6th argument */
                   "call *%r12\n"

                   __ASM_LOCAL_LABEL("trace_syscall_ret") ":\n\t"
                   "movq %rax,%r12\n\t"            /* retval */
                   "movl 0x18(%rbp),%edi\n\t"      /* frame->syscall_id */
                   "movq %r12,%rsi\n\t"            /* retval */
                   "call " __ASM_NAME("trace_sysret") "\n\t"
                   "leaq -0x98(%rbp),%rcx\n\t"     /* syscall frame */
                   "movq %r12,%rax\n\t"
                   "jmp " __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_return") "\n"

                   __ASM_LOCAL_LABEL("bad_syscall") ":\n\t"
                   "movl $0xc000001c,%eax\n\t"     /* STATUS_INVALID_SYSTEM_SERVICE */
                   "movq %rsp,%rcx\n\t"
                   "jmp " __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_return") )

__ASM_GLOBAL_FUNC( __wine_syscall_dispatcher_return,
                   "movq %rsp,%rcx\n\t"
                   "leaq 0x98(%rcx),%rbp\n\t"
                   "testl $1,0x380(%r13)\n\t"      /* thread_data->syscall_trace */
                   "jnz " __ASM_LOCAL_LABEL("trace_syscall_ret" ) "\n\t"
                   "jmp " __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_return") )

__ASM_GLOBAL_FUNC( __wine_syscall_dispatcher_instrumentation,
                   "movq %gs:0x378,%rcx\n\t"       /* thread_data->syscall_frame */
                   "popq 0x70(%rcx)\n\t"           /* frame->rip */
                   __ASM_CFI(".cfi_adjust_cfa_offset -8\n\t")
                   __ASM_CFI_REG_IS_AT2(rip, rcx, 0xf0,0x00)
                   "pushfq\n\t"
                   __ASM_CFI(".cfi_adjust_cfa_offset 8\n\t")
                   "popq 0x80(%rcx)\n\t"
                   __ASM_CFI(".cfi_adjust_cfa_offset -8\n\t")
                   "movl $0x10000,0xb4(%rcx)\n\t"    /* frame->restore_flags <- RESTORE_FLAGS_INSTRUMENTATION */
                   "jmp " __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_prolog_end") )


/***********************************************************************
 *           __wine_unix_call_dispatcher
 */
__ASM_GLOBAL_FUNC( __wine_unix_call_dispatcher,
                   "movq %rcx,%r10\n\t"
                   __ASM_LOCAL_LABEL("__wine_unix_call_dispatcher_gs_load") ":\n\t"
                   "movq %gs:0x378,%rcx\n\t"       /* thread_data->syscall_frame */
                   "popq 0x70(%rcx)\n\t"           /* frame->rip */
                   __ASM_CFI(".cfi_adjust_cfa_offset -8\n\t")
                   __ASM_CFI_REG_IS_AT2(rip, rcx, 0xf0,0x00)
                   "movl $0x20000,0xb4(%rcx)\n\t"  /* frame->restore_flags <- RESTORE_FLAGS_INCOMPLETE_FRAME_CONTEXT */
                   __ASM_LOCAL_LABEL("__wine_unix_call_dispatcher_prolog_end") ":\n\t"
                   "movq %rbx,0x08(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT1(rbx, rcx, 0x08)
                   "movq %rsi,0x20(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT1(rsi, rcx, 0x20)
                   "movq %rdi,0x28(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT1(rdi, rcx, 0x28)
                   "movq %r12,0x50(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT2(r12, rcx, 0xd0, 0x00)
                   "movq %r13,0x58(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT2(r13, rcx, 0xd8, 0x00)
                   "movq %r14,0x60(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT2(r14, rcx, 0xe0, 0x00)
                   "movq %r15,0x68(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT2(r15, rcx, 0xe8, 0x00)
                   "movq %rsp,0x88(%rcx)\n\t"
                   __ASM_CFI_CFA_IS_AT2(rcx, 0x88, 0x01)
                   "movq %rbp,0x98(%rcx)\n\t"
                   __ASM_CFI_REG_IS_AT2(rbp, rcx, 0x98, 0x01)
                   "movq %gs:0x30,%r13\n\t"
                   "stmxcsr 0xd8(%rcx)\n\t"        /* frame->xsave.MxCsr */
                   "movdqa %xmm6,0x1c0(%rcx)\n\t"
                   "movdqa %xmm7,0x1d0(%rcx)\n\t"
                   "movdqa %xmm8,0x1e0(%rcx)\n\t"
                   "movdqa %xmm9,0x1f0(%rcx)\n\t"
                   "movdqa %xmm10,0x200(%rcx)\n\t"
                   "movdqa %xmm11,0x210(%rcx)\n\t"
                   "movdqa %xmm12,0x220(%rcx)\n\t"
                   "movdqa %xmm13,0x230(%rcx)\n\t"
                   "movdqa %xmm14,0x240(%rcx)\n\t"
                   "movdqa %xmm15,0x250(%rcx)\n\t"
                   /* switch to kernel stack */
                   "movq %rcx,%rsp\n\t"
                   /* we're now on the kernel stack, stitch unwind info with previous frame */
                   __ASM_CFI(".cfi_remember_state\n\t")
                   __ASM_CFI_CFA_IS_AT2(rsp, 0xa8, 0x01) /* frame->syscall_cfa */
                   __ASM_CFI(".cfi_offset %rip,-0x08\n\t")
                   __ASM_CFI(".cfi_offset %rbp,-0x10\n\t")
                   __ASM_CFI(".cfi_offset %rbx,-0x18\n\t")
                   __ASM_CFI(".cfi_offset %r12,-0x20\n\t")
                   __ASM_CFI(".cfi_offset %r13,-0x28\n\t")
                   __ASM_CFI(".cfi_offset %r14,-0x30\n\t")
                   __ASM_CFI(".cfi_offset %r15,-0x38\n\t")
                   __ASM_CFI(".cfi_undefined %rdi\n\t")
                   __ASM_CFI(".cfi_undefined %rsi\n\t")
#ifdef __linux__
                   "movb $0,0x340(%r13)\n\t"       /* amd64_thread_data()->syscall_dispatch */
                   "movq 0x320(%r13),%rsi\n\t"     /* amd64_thread_data()->pthread_teb */
                   "testq %rsi,%rsi\n\t"
                   "jz 2f\n\t"
                   "cmpb $0,0x7ffe028a\n\t"        /* user_shared_data->ProcessorFeatures[PF_RDWRFSGSBASE_AVAILABLE] */
                   "jz 1f\n\t"
                   "wrfsbase %rsi\n\t"
                   "jmp 2f\n"
                   "1:\tmov $0x1002,%edi\n\t"      /* ARCH_SET_FS */
                   "mov $158,%eax\n\t"             /* SYS_arch_prctl */
                   "syscall\n\t"
                   "2:\n\t"
#elif defined(__FreeBSD__)
                   "movq 0x320(%r13),%rsi\n\t"     /* amd64_thread_data()->pthread_teb */
                   "testq %rsi,%rsi\n\t"
                   "jz 2f\n\t"
                   "cmpb $0,0x7ffe028a\n\t"        /* user_shared_data->ProcessorFeatures[PF_RDWRFSGSBASE_AVAILABLE] */
                   "jz 1f\n\t"
                   "wrfsbase %rsi\n\t"
                   "jmp 2f\n"
                   "1:\n\t"
                   "pushq %r8\n\t"
                   "pushq %r9\n\t"
                   "pushq %r10\n\t"
                   "pushq %r11\n\t"
                   "movq $0xa5,%rax\n\t"           /* sysarch */
                   "movq $0x81,%rdi\n\t"           /* AMD64_SET_FSBASE */
                   "syscall\n\t"
                   "popq %r11\n\t"
                   "popq %r10\n\t"
                   "popq %r9\n\t"
                   "popq %r8\n\t"
                   "2:\n\t"
#elif defined(__HAIKU__)
                   "movq 0x320(%r13),%rdi\n\t"     /* amd64_thread_data()->pthread_teb */
                   "testq %rdi,%rdi\n\t"
                   "jz 2f\n\t"
                   "call " __ASM_NAME("haiku_set_fs_base_regs") "\n"
                   "2:\n\t"
#elif defined __APPLE__
                   "movq 0x320(%r13),%rdi\n\t"     /* amd64_thread_data()->pthread_teb */
                   "xorl %esi,%esi\n\t"
                   "movl $0x3000003,%eax\n\t"      /* _thread_set_tsd_base */
                   "syscall\n\t"
#endif
                   "ldmxcsr 0x33c(%r13)\n\t"       /* amd64_thread_data()->mxcsr */
                   "movq %r8,%rdi\n\t"             /* args */
                   "callq *(%r10,%rdx,8)\n\t"
                   "movq %rsp,%rcx\n\t"
                   "ldmxcsr 0xd8(%rcx)\n\t"        /* frame->xsave.MxCsr */
                   "movdqa 0x1c0(%rcx),%xmm6\n\t"
                   "movdqa 0x1d0(%rcx),%xmm7\n\t"
                   "movdqa 0x1e0(%rcx),%xmm8\n\t"
                   "movdqa 0x1f0(%rcx),%xmm9\n\t"
                   "movdqa 0x200(%rcx),%xmm10\n\t"
                   "movdqa 0x210(%rcx),%xmm11\n\t"
                   "movdqa 0x220(%rcx),%xmm12\n\t"
                   "movdqa 0x230(%rcx),%xmm13\n\t"
                   "movdqa 0x240(%rcx),%xmm14\n\t"
                   "movdqa 0x250(%rcx),%xmm15\n\t"
                   "testl $0xffff,0xb4(%rcx)\n\t"  /* frame->restore_flags */
                   "jnz " __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_return") "\n\t"
#ifdef __HAIKU__
                   "movq 0x348(%r13),%rdi\n\t"     /* amd64_thread_data()->wow_fs_base */
                   "testq %rdi,%rdi\n\t"
                   "jz 1f\n\t"
                   "call " __ASM_NAME("haiku_set_fs_base_regs") "\n"
                   "1:\n\t"
#endif
                   /* switch to user stack */
                   "movq 0x88(%rcx),%rsp\n\t"
                   __ASM_CFI(".cfi_restore_state\n\t")
#if defined(__linux__) || defined(__FreeBSD__) || defined(__HAIKU__)
                   "movb $1,0x340(%r13)\n\t"       /* amd64_thread_data()->syscall_dispatch */
                   "movw 0x338(%r13),%dx\n"        /* amd64_thread_data()->fs */
                   "testw %dx,%dx\n\t"
                   "jz 1f\n\t"
                   "movw %dx,%fs\n"
# ifdef __FreeBSD__
                   /* reset %ss (after sysret) for AMD */
                   "movw $0x3b,%dx\n\t"           /* GSEL(GUDATA_SEL, SEL_UPL) */
                   "movw %dx,%ss\n\t"
# endif
                   "1:\n\t"
#elif defined __APPLE__
                   "movq %rax,%rdx\n\t"
                   "movq %rcx,%r14\n\t"
                   "movq %r13,%rdi\n\t"            /* teb */
                   "xorl %esi,%esi\n\t"
                   "movl $0x3000003,%eax\n\t"      /* _thread_set_tsd_base */
                   "syscall\n\t"
                   "movq %r14,%rcx\n\t"
                   "movq %rdx,%rax\n\t"
                   "movq 0x60(%rcx),%r14\n\t"
#endif
                   "movq 0x58(%rcx),%r13\n\t"
                   "movq 0x28(%rcx),%rdi\n\t"
                   "movq 0x20(%rcx),%rsi\n\t"
                   "pushq 0x70(%rcx)\n\t"          /* frame->rip */
                   "ret" )

__ASM_GLOBAL_POINTER( __ASM_NAME("__wine_syscall_dispatcher_prolog_end_ptr"),
                      __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_prolog_end") )
__ASM_GLOBAL_POINTER( __ASM_NAME("__wine_syscall_dispatcher_gs_load_ptr"),
                      __ASM_LOCAL_LABEL("__wine_syscall_dispatcher_gs_load") )
__ASM_GLOBAL_POINTER( __ASM_NAME("__wine_unix_call_dispatcher_prolog_end_ptr"),
                      __ASM_LOCAL_LABEL("__wine_unix_call_dispatcher_prolog_end") )
__ASM_GLOBAL_POINTER( __ASM_NAME("__wine_unix_call_dispatcher_gs_load_ptr"),
                      __ASM_LOCAL_LABEL("__wine_unix_call_dispatcher_gs_load") )

#endif  /* __x86_64__ */
