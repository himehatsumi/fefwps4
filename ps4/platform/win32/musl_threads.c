// OpenOrbis' libc is musl 1.1.2x. musl takes its internal locks (malloc's bins and heap, __lock users such as the environment and
// atexit) only once libc.threads_minus_1 is non-zero, and only musl's own pthread_create raises it. Our threads come from libkernel's
// pthread_create, so musl believed the program single-threaded and every thread used malloc unlocked: the heap was corrupted within
// milliseconds of start-up (seen on the console as one std::wstring overwritten by another allocation, and libc++ path conversions
// failing with "locale not supported" on garbage input).
//
// Raise the count before anything else runs. In this build musl's lock slow paths spin (its __wait is an empty stub), and no futex
// syscall is made, so this is safe on the PS4 kernel. struct __libc here: int can_do_threads, threaded, secure, threads_minus_1 (0xc),
// checked against the disassembly of __lock and malloc ("cmpl $0x0, __libc+0xc").
// `threaded` stays 0: it switches stdio to __lockfile, which reads musl's thread pointer through %fs (libkernel's, not musl's, here).

extern char __libc[];

__attribute__((constructor(101))) static void fefw_musl_enable_locks(void) {
    volatile int* threads_minus_1 = (volatile int*)(__libc + 0xc);
    if (*threads_minus_1 < 1) *threads_minus_1 = 1;
}
