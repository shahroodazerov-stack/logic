/* LINK: */
/* Signal delivery, disposition and process termination as documented in
 * sigaction(2), siginfo in <sys/signal.h>, wait(2) and posix_spawn(2). The
 * program runs itself with an argument to act as a child. */
#include "check.h"
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <setjmp.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
static const char *self;

static int run(const char *arg)
{
	pid_t pid;
	int status = -1;
	char *argv[] = { (char *)self, (char *)arg, NULL };
	if (posix_spawn(&pid, self, NULL, NULL, argv, environ))
		return -1;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR);
	return status;
}

static __attribute__((noinline)) void crash_here(void) { *(volatile int *)8 = 1; __asm__(""); }
static __attribute__((noinline)) void crash_caller(void) { crash_here(); __asm__(""); }

static int child(const char *how)
{
	if (!strcmp(how, "segv")) crash_caller();
	if (!strcmp(how, "null-call")) { void (*volatile nowhere)(void) = NULL; nowhere(); }
	if (!strcmp(how, "ill")) __asm__("ud2");
	if (!strcmp(how, "trap")) __asm__("int3");
	if (!strcmp(how, "abort")) abort();
	if (!strcmp(how, "div")) __asm__("xorl %%ecx, %%ecx; xorl %%edx, %%edx; idivl %%ecx" ::: "eax", "ecx", "edx");
	if (!strcmp(how, "bus")) {
		int *page = mmap(NULL, 4096, PROT_READ, MAP_ANON | MAP_PRIVATE, -1, 0);
		*(volatile int *)page = 1;
	}
	if (!strcmp(how, "kill")) kill(getpid(), SIGKILL);
	if (!strcmp(how, "term")) raise(SIGTERM);
	if (!strcmp(how, "exit")) exit(300);
	if (!strcmp(how, "stack")) { char big[1 << 16]; memset(big, 1, sizeof big); child(how); __asm__("" :: "r"(big)); }
	if (!strcmp(how, "disposition")) {
		struct sigaction usr1, usr2, chld;
		sigset_t mask;
		sigaction(SIGUSR1, NULL, &usr1);
		sigaction(SIGUSR2, NULL, &usr2);
		sigaction(SIGCHLD, NULL, &chld);
		sigprocmask(0, NULL, &mask);
		return (usr1.sa_handler == SIG_IGN) | (usr2.sa_handler == SIG_IGN) << 1 |
			(chld.sa_handler == SIG_IGN) << 2 | sigismember(&mask, SIGHUP) << 3 | (getsid(0) == getpid()) << 4 |
			(getpgrp() == getpid()) << 5;
	}
	return 99;
}

static void termination(void)
{
	static const struct { const char *how; int signal; } cases[] = {
		{ "segv", SIGSEGV }, { "null-call", SIGSEGV }, { "ill", SIGILL }, { "trap", SIGTRAP }, { "abort", SIGABRT },
		{ "div", SIGFPE }, { "bus", SIGBUS }, { "kill", SIGKILL }, { "term", SIGTERM }, { "stack", SIGSEGV },
	};
	for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
		int status = run(cases[i].how);
		CHECK(WIFSIGNALED(status) && WTERMSIG(status) == cases[i].signal, "%s: status %x", cases[i].how, status);
	}
	int status = run("exit");
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 300 % 256, "status %x", status);
	status = system("kill -9 $$");
	CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL, "status %x", status);
	/* a shell that waits for a program that dies reports 128 + the signal */
	char command[2048];
	snprintf(command, sizeof command, "'%s' segv 2>/dev/null; exit $?", self);
	status = system(command);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 128 + SIGSEGV, "status %x", status);
}

/* The report has to say what crashed, where, and in which images. */
static void crash_report(void)
{
	char directory[1024], path[2048] = "", *text = calloc(1, 1 << 20);
	snprintf(directory, sizeof directory, "%s/Library/Logs/DiagnosticReports", getenv("HOME"));
	pid_t pid = fork();
	if (!pid) { crash_caller(); _exit(0); }
	int status;
	CHECK_EQ(waitpid(pid, &status, 0), pid);
	DIR *dir = opendir(directory);
	CHECK(dir != NULL, "%s: %s", directory, strerror(errno));
	if (!dir) return;
	char suffix[32];
	snprintf(suffix, sizeof suffix, "_%d.crash", pid);
	for (struct dirent *entry; (entry = readdir(dir)); )
		if (strstr(entry->d_name, suffix) && !strncmp(entry->d_name, "signals_", 8))
			snprintf(path, sizeof path, "%s/%s", directory, entry->d_name);
	closedir(dir);
	int fd = open(path, O_RDONLY);
	CHECK(fd >= 0, "no report for %d in %s", pid, directory);
	if (fd < 0) return;
	read(fd, text, (1 << 20) - 1);
	close(fd);
	unlink(path);
	CHECK(strstr(text, "EXC_BAD_ACCESS (SIGSEGV)"), "exception");
	CHECK(strstr(text, "0x0000000000000008"), "address");
	CHECK(strstr(text, "crash_here + "), "crashed function");
	CHECK(strstr(text, "crash_caller + "), "caller");
	CHECK(strstr(text, "libSystem.B.dylib <"), "images");
	free(text);
}

static volatile sig_atomic_t hits, seen_code, seen_masked, seen_pid, seen_status;
static void *volatile seen_address;
static sigjmp_buf jump;
static void on_fault(int sig, siginfo_t *info, void *context)
{
	hits++; seen_code = info->si_code; seen_address = info->si_addr;
	siglongjmp(jump, sig);
}
static int fault(int sig, const char *how, void *address)
{
	struct sigaction action = { .sa_sigaction = on_fault, .sa_flags = SA_SIGINFO }, old;
	sigaction(sig, &action, &old);
	hits = 0;
	int got = sigsetjmp(jump, 1);
	if (!got) {
		if (address) *(volatile int *)address = 1;
		else child(how);
	}
	sigaction(sig, &old, NULL);
	return got;
}

static void fault_information(void)
{
	int *page = mmap(NULL, 4096, PROT_READ, MAP_ANON | MAP_PRIVATE, -1, 0);
	CHECK_EQ(fault(SIGBUS, NULL, page + 5), SIGBUS);
	CHECK(seen_address == page + 5, "%p", seen_address);
	munmap(page, 4096);
	CHECK_EQ(fault(SIGSEGV, NULL, page + 7), SIGSEGV);
	CHECK(seen_address == page + 7, "%p", seen_address);
	CHECK_EQ(seen_code, SEGV_MAPERR);
	CHECK_EQ(fault(SIGFPE, "div", NULL), SIGFPE);
	CHECK_EQ(seen_code, FPE_INTDIV);
	CHECK_EQ(fault(SIGILL, "ill", NULL), SIGILL);
	CHECK_EQ(fault(SIGTRAP, "trap", NULL), SIGTRAP);
	/* the mask is restored each time, so the same fault can be taken again */
	CHECK_EQ(fault(SIGSEGV, NULL, page), SIGSEGV);
	CHECK_EQ(fault(SIGSEGV, NULL, page), SIGSEGV);
}

/* skips the two-byte ud2 and changes a register, which the return must honour */
static void on_skip(int sig, siginfo_t *info, void *context)
{
	ucontext_t *uc = context;
	uc->uc_mcontext->__ss.__rip += 2;
	uc->uc_mcontext->__ss.__rax = 1234;
	((double *)&uc->uc_mcontext->__fs.__fpu_xmm3)[0] = 2.5;
}
static void context(void)
{
	struct sigaction action = { .sa_sigaction = on_skip, .sa_flags = SA_SIGINFO }, old;
	sigaction(SIGILL, &action, &old);
	long rax = 0;
	double value = 0;
	__asm__ volatile("ud2; movsd %%xmm3, %1" : "=a"(rax), "=m"(value) :: "xmm3");
	CHECK_EQ(rax, 1234);
	CHECK_NEAR(value, 2.5, 0);
	sigaction(SIGILL, &old, NULL);
}

static void on_signal(int sig, siginfo_t *info, void *context)
{
	sigset_t mask;
	hits++;
	seen_code = info->si_code; seen_pid = info->si_pid; seen_status = info->si_status;
	sigprocmask(0, NULL, &mask);
	seen_masked = sigismember(&mask, SIGUSR1) | sigismember(&mask, SIGUSR2) << 1 | sigismember(&mask, SIGIO) << 2 | sigismember(&mask, SIGHUP) << 3;
}

static void handler_mask(void)
{
	struct sigaction action = { .sa_sigaction = on_signal, .sa_flags = SA_SIGINFO }, query;
	sigset_t block, old, pending;
	sigemptyset(&block); sigaddset(&block, SIGHUP);
	sigprocmask(SIG_BLOCK, &block, &old);
	/* USR2 and IO have different numbers on Linux */
	sigemptyset(&action.sa_mask); sigaddset(&action.sa_mask, SIGUSR2); sigaddset(&action.sa_mask, SIGIO);
	sigaction(SIGUSR1, &action, NULL);
	sigaction(SIGUSR1, NULL, &query);
	CHECK_EQ(query.sa_mask, action.sa_mask);
	CHECK(query.sa_sigaction == on_signal, "handler");
	hits = 0;
	kill(getpid(), SIGUSR1);
	CHECK_EQ(hits, 1);
	CHECK_EQ(seen_masked, 1 | 2 | 4 | 8);
	CHECK_EQ(seen_pid, getpid());
	CHECK_EQ(seen_code, SI_USER);
	action.sa_flags |= SA_NODEFER;
	sigemptyset(&action.sa_mask);
	sigaction(SIGUSR1, &action, NULL);
	raise(SIGUSR1);
	CHECK_EQ(seen_masked, 8);
	CHECK_EQ(hits, 2);

	/* pending while blocked, delivered when unblocked */
	sigaddset(&block, SIGUSR1);
	sigprocmask(SIG_BLOCK, &block, NULL);
	kill(getpid(), SIGUSR1);
	CHECK_EQ(hits, 2);
	CHECK_EQ(sigpending(&pending), 0);
	CHECK(sigismember(&pending, SIGUSR1), "%x", pending);
	CHECK(!sigismember(&pending, SIGUSR2), "%x", pending);
	int got = 0;
	CHECK_EQ(sigwait(&block, &got), 0);
	CHECK_EQ(got, SIGUSR1);
	CHECK_EQ(hits, 2);
	kill(getpid(), SIGUSR1);
	sigprocmask(SIG_SETMASK, &old, NULL);
	CHECK_EQ(hits, 3);

	/* one shot */
	action.sa_flags = SA_SIGINFO | SA_RESETHAND;
	sigaction(SIGUSR1, &action, NULL);
	raise(SIGUSR1);
	CHECK_EQ(hits, 4);
	sigaction(SIGUSR1, NULL, &query);
	CHECK(query.sa_handler == SIG_DFL, "reset");
}

static void interruption(void)
{
	struct sigaction action = { .sa_sigaction = on_signal, .sa_flags = SA_SIGINFO };
	struct itimerval soon = { .it_value = { 0, 30000 } };
	int fds[2];
	char byte;
	pipe(fds);
	sigaction(SIGALRM, &action, NULL);
	hits = 0;
	setitimer(ITIMER_REAL, &soon, NULL);
	errno = 0;
	CHECK_EQ(read(fds[0], &byte, 1), -1);
	CHECK_EQ(errno, EINTR);
	CHECK_EQ(hits, 1);

	/* with SA_RESTART the read goes on until the child writes */
	action.sa_flags |= SA_RESTART;
	sigaction(SIGALRM, &action, NULL);
	pid_t pid = fork();
	if (!pid) { usleep(200000); write(fds[1], "x", 1); _exit(0); }
	setitimer(ITIMER_REAL, &soon, NULL);
	CHECK_EQ(read(fds[0], &byte, 1), 1);
	CHECK_EQ(hits, 2);
	CHECK_EQ(waitpid(pid, NULL, 0), pid);

	/* ignored signals don't interrupt anything */
	signal(SIGALRM, SIG_IGN);
	setitimer(ITIMER_REAL, &soon, NULL);
	CHECK_EQ(usleep(100000), 0);
	/* discarded by default */
	static const int harmless[] = { SIGURG, SIGIO, SIGWINCH, SIGINFO, SIGCONT, SIGCHLD };
	for (size_t i = 0; i < sizeof harmless / sizeof *harmless; i++) {
		struct sigaction query;
		sigaction(harmless[i], NULL, &query);
		CHECK(query.sa_handler == SIG_DFL, "signal %d", harmless[i]);
		CHECK_EQ(kill(getpid(), harmless[i]), 0);
	}
	signal(SIGALRM, SIG_DFL);
	close(fds[0]); close(fds[1]);
}

static void children(void)
{
	struct sigaction action = { .sa_sigaction = on_signal, .sa_flags = SA_SIGINFO | SA_RESTART };
	siginfo_t info;
	sigaction(SIGCHLD, &action, NULL);
	pid_t pid = fork();
	if (!pid) _exit(7);
	memset(&info, 0, sizeof info);
	CHECK_EQ(waitid(P_PID, pid, &info, WEXITED), 0);
	CHECK_EQ(info.si_pid, pid);
	CHECK_EQ(info.si_code, CLD_EXITED);
	CHECK_EQ(info.si_status, 7);
	CHECK_EQ(seen_pid, pid);
	CHECK_EQ(seen_code, CLD_EXITED);
	CHECK_EQ(seen_status, 7);
	signal(SIGCHLD, SIG_DFL);

	pid = fork();
	if (!pid) { kill(getpid(), SIGUSR1); _exit(0); }
	CHECK_EQ(waitid(P_PID, pid, &info, WEXITED), 0);
	CHECK_EQ(info.si_code, CLD_KILLED);
	CHECK_EQ(info.si_status, SIGUSR1);

	/* job control */
	int status;
	pid = fork();
	if (!pid) { raise(SIGSTOP); _exit(3); }
	CHECK_EQ(waitpid(pid, &status, WUNTRACED), pid);
	CHECK(WIFSTOPPED(status) && WSTOPSIG(status) == SIGSTOP, "%x", status);
	CHECK_EQ(waitpid(pid, &status, WNOHANG), 0);
	kill(pid, SIGCONT);
	CHECK_EQ(waitpid(pid, &status, 0), pid);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 3, "%x", status);
	CHECK_EQ(waitpid(pid, &status, 0), -1);
	CHECK_EQ(errno, ECHILD);
	hits = 0;
	sigaction(SIGCONT, &action, NULL);
	raise(SIGCONT);
	CHECK_EQ(hits, 1);
	signal(SIGCONT, SIG_DFL);
}

static int spawn_disposition(posix_spawnattr_t *attributes)
{
	pid_t pid;
	int status = -1;
	char *argv[] = { (char *)self, "disposition", NULL };
	CHECK_EQ(posix_spawn(&pid, self, NULL, attributes, argv, environ), 0);
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status), "%x", status);
	return WEXITSTATUS(status);
}

static void spawn_attributes(void)
{
	struct sigaction action = { .sa_sigaction = on_signal, .sa_flags = SA_SIGINFO };
	posix_spawnattr_t attributes;
	sigset_t set;
	sigaction(SIGUSR2, &action, NULL);
	signal(SIGUSR1, SIG_IGN);
	CHECK_EQ(spawn_disposition(NULL), 1); /* ignored stays, caught is reset */
	posix_spawnattr_init(&attributes);
	sigemptyset(&set); sigaddset(&set, SIGUSR1);
	posix_spawnattr_setsigdefault(&attributes, &set);
	posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGDEF);
	CHECK_EQ(spawn_disposition(&attributes), 0);
	sigemptyset(&set); sigaddset(&set, SIGHUP);
	posix_spawnattr_setsigmask(&attributes, &set);
	posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);
	CHECK_EQ(spawn_disposition(&attributes), 8);
	posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP);
	CHECK_EQ(spawn_disposition(&attributes), 32);
	posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGDEF | 0x0400 /* POSIX_SPAWN_SETSID */);
	CHECK_EQ(spawn_disposition(&attributes), 48);
	posix_spawnattr_destroy(&attributes);
	signal(SIGUSR1, SIG_DFL);
	signal(SIGUSR2, SIG_DFL);

	/* a failure is the return value and leaves no child behind */
	pid_t pid;
	char *argv[] = { "x", NULL };
	CHECK_EQ(posix_spawn(&pid, "/nonexistent", NULL, NULL, argv, environ), ENOENT);
	CHECK_EQ(posix_spawn(&pid, "/usr", NULL, NULL, argv, environ), EACCES);
	CHECK_EQ(waitpid(-1, NULL, WNOHANG), -1);
	CHECK_EQ(errno, ECHILD);
}

static char alternate[SIGSTKSZ * 2];
static volatile int on_alternate;
static void on_stack(int sig)
{
	char here;
	on_alternate = &here > alternate && &here < alternate + sizeof alternate;
}
static void alternate_stack(void)
{
	stack_t stack = { .ss_sp = alternate, .ss_size = sizeof alternate }, old, query;
	CHECK_EQ(sigaltstack(&stack, &old), 0);
	CHECK_EQ(sigaltstack(NULL, &query), 0);
	CHECK(query.ss_sp == alternate && query.ss_size == sizeof alternate && !query.ss_flags, "query");
	struct sigaction action = { .sa_handler = on_stack, .sa_flags = SA_ONSTACK };
	sigaction(SIGUSR1, &action, NULL);
	raise(SIGUSR1);
	CHECK(on_alternate, "on the alternate stack");
	CHECK_EQ(sigaltstack(&old, NULL), 0);
	signal(SIGUSR1, SIG_DFL);
}

static void unknown_system_call(void)
{
	fflush(stdout);
	int saved = dup(2);
	int fds[2];
	pipe(fds);
	dup2(fds[1], 2); dup2(fds[1], 1);
	errno = 0;
	int first = syscall(599), first_errno = errno;
	errno = 0;
	int second = syscall(100000), second_errno = errno;
	dup2(saved, 2); dup2(saved, 1);
	CHECK_EQ(first, -1); CHECK_EQ(first_errno, ENOSYS);
	CHECK_EQ(second, -1); CHECK_EQ(second_errno, ENOSYS);
	close(fds[0]); close(fds[1]); close(saved);
}

int main(int argc, char **argv)
{
	self = argv[0];
	if (argc > 1)
		return child(argv[1]);
	CASE(termination);
	CASE(crash_report);
	CASE(fault_information);
	CASE(context);
	CASE(handler_mask);
	CASE(interruption);
	CASE(children);
	CASE(spawn_attributes);
	CASE(alternate_stack);
	CASE(unknown_system_call);
	return CHECK_DONE();
}
