/* LINK: system */
/* System calls that audio programs use besides the common ones: asynchronous and scattered file
 * access, exchanging files, System V shared memory, locks across processes, thread times.
 * Contracts: the manual pages of the calls, POSIX.1-2008. */
#include "check.h"
#include <aio.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define FAILS(call, error) do { errno = 0; CHECK_EQ(call, -1); CHECK_EQ(errno, error); } while (0)
int renameatx_np(int, const char *, int, const char *, unsigned int);
extern int __ulock_wait2(uint32_t operation, void *addr, uint64_t value, uint64_t timeout, uint64_t value2);
extern int __ulock_wake(uint32_t operation, void *addr, uint64_t value);

static int temporary(char *name)
{
	strcpy(name, "/tmp/kernelcalls.XXXXXX");
	return mkstemp(name);
}

static volatile sig_atomic_t signals;
static void count(int s) { signals++; }
static void asynchronous_io(void)
{
	char name[64], out[8][1000], in[8][1000];
	const int fd = temporary(name);
	struct aiocb cb[8]; const struct aiocb *list[8];
	memset(cb, 0, sizeof(cb));
	signal(SIGUSR1, count);
	for (int i = 0; i < 8; i++)
	{
		memset(out[i], 'a' + i, 1000);
		cb[i] = (struct aiocb){ .aio_fildes = fd, .aio_offset = (7 - i) * 1000, .aio_buf = out[i], .aio_nbytes = 1000, .aio_sigevent = { .sigev_notify = i ? SIGEV_NONE : SIGEV_SIGNAL, .sigev_signo = SIGUSR1 } };
		list[i] = &cb[i];
		CHECK_EQ(aio_write(&cb[i]), 0);
	}
	for (int i = 0; i < 8; i++)
	{
		while (aio_error(&cb[i]) == EINPROGRESS) CHECK_EQ(aio_suspend(&list[i], 1, NULL), 0);
		CHECK_EQ(aio_error(&cb[i]), 0); CHECK_EQ(aio_return(&cb[i]), 1000);
		FAILS(aio_return(&cb[i]), EINVAL);	/* only once */
	}
	for (int i = 0; i < 100 && !signals; i++) usleep(1000);
	CHECK_EQ(signals, 1);
	struct aiocb sync = { .aio_fildes = fd };
	CHECK_EQ(aio_fsync(O_SYNC, &sync), 0);
	while (aio_error(&sync) == EINPROGRESS) usleep(100);
	CHECK_EQ(aio_return(&sync), 0);
	for (int i = 0; i < 8; i++)
		cb[i] = (struct aiocb){ .aio_fildes = fd, .aio_offset = i * 1000, .aio_buf = in[i], .aio_nbytes = 1000, .aio_lio_opcode = LIO_READ };
	CHECK_EQ(lio_listio(LIO_WAIT, (struct aiocb **) list, 8, NULL), 0);
	for (int i = 0; i < 8; i++) { CHECK_EQ(aio_return(&cb[i]), 1000); CHECK(!memcmp(in[i], out[7 - i], 1000)); }
	cb[0] = (struct aiocb){ .aio_fildes = fd, .aio_offset = 7500, .aio_buf = in[0], .aio_nbytes = 1000 };
	CHECK_EQ(aio_read(&cb[0]), 0); while (aio_error(&cb[0]) == EINPROGRESS) ; CHECK_EQ(aio_return(&cb[0]), 500);	/* the end of the file */
	CHECK_EQ(aio_cancel(fd, NULL), AIO_ALLDONE);
	cb[0].aio_fildes = 999; FAILS(aio_read(&cb[0]), EBADF);
	FAILS(aio_error(&cb[1]), EINVAL);
	FAILS(aio_suspend(list, 0, NULL), EINVAL);
	close(fd); unlink(name);
}

static void scattered_io(void)
{
	char name[64], a[4], b[7];
	const int fd = temporary(name);
	struct iovec w[2] = { { "head", 4 }, { "samples", 7 } }, r[2] = { { a, 4 }, { b, 7 } };
	const off_t far = 5000000000;	/* a session may well be larger than 4 GB */
	CHECK_EQ(pwritev(fd, w, 2, far), 11);
	CHECK_EQ(preadv(fd, r, 2, far), 11);
	CHECK(!memcmp(a, "head", 4) && !memcmp(b, "samples", 7));
	CHECK_EQ(lseek(fd, 0, SEEK_CUR), 0);
	struct stat st; fstat(fd, &st); CHECK_EQ(st.st_size, far + 11);
	FAILS(preadv(-1, r, 2, 0), EBADF);
	close(fd); unlink(name);
}

static void exchange_and_exclusive_rename(void)
{
	char a[64], b[64], c[80], x[4] = "";
	int fd = temporary(a); write(fd, "aaa", 3); close(fd);
	fd = temporary(b); write(fd, "bbb", 3); close(fd);
	CHECK_EQ(renameatx_np(AT_FDCWD, a, AT_FDCWD, b, RENAME_SWAP), 0);
	fd = open(a, O_RDONLY); read(fd, x, 3); close(fd); CHECK(!strcmp(x, "bbb"));
	fd = open(b, O_RDONLY); read(fd, x, 3); close(fd); CHECK(!strcmp(x, "aaa"));
	FAILS(renamex_np(a, b, RENAME_EXCL), EEXIST);
	snprintf(c, sizeof(c), "%s.new", a);
	CHECK_EQ(renamex_np(a, c, RENAME_EXCL), 0);
	CHECK_EQ(access(a, F_OK), -1); CHECK_EQ(access(c, F_OK), 0);
	FAILS(renamex_np(a, b, RENAME_SWAP), ENOENT);
	FAILS(renamex_np(c, b, RENAME_SWAP | RENAME_EXCL), EINVAL);
	unlink(b); unlink(c);
}

static void shared_memory(void)
{
	const int id = shmget(IPC_PRIVATE, 100000, IPC_CREAT | 0600);
	CHECK(id >= 0, "%d", errno);
	int *p = shmat(id, NULL, 0);
	CHECK(p != (void *) -1);
	struct shmid_ds ds;
	CHECK_EQ(shmctl(id, IPC_STAT, &ds), 0);
	CHECK_EQ(ds.shm_segsz, 100000); CHECK_EQ(ds.shm_nattch, 1); CHECK_EQ(ds.shm_perm.mode & 0777, 0600); CHECK_EQ(ds.shm_perm.uid, getuid());
	const pid_t child = fork();
	if (!child) { int *q = shmat(id, NULL, 0); q[20000] = 42; _exit(shmdt(q)); }
	int status; waitpid(child, &status, 0);
	CHECK_EQ(status, 0); CHECK_EQ(p[20000], 42);
	CHECK_EQ(shmctl(id, IPC_RMID, NULL), 0);
	CHECK_EQ(shmdt(p), 0);
	FAILS(shmdt(p), EINVAL);
	FAILS((long) shmat(id, NULL, 0), EINVAL);
	FAILS(shmctl(id, 77, &ds), EINVAL);
}

static uint64_t *word;
static void *wake(void *p) { usleep(20000); __atomic_store_n(word, 2, __ATOMIC_SEQ_CST); __ulock_wake(6, word, 0); return NULL; }
static void waiting_on_an_address(void)
{
	word = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
	*word = 1;
	const pid_t child = fork();
	if (!child) { wake(NULL); _exit(0); }
	while (__atomic_load_n(word, __ATOMIC_SEQ_CST) == 1) CHECK(__ulock_wait2(6, word, 1, 2000000000, 0) >= 0, "%d", errno);
	waitpid(child, NULL, 0);
	const uint64_t before = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	FAILS(__ulock_wait2(5, word, 2, 30000000, 0), ETIMEDOUT);
	const double ms = (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - before) * 1e-6;
	CHECK(ms >= 30 && ms < 300, "%g", ms);
	CHECK(__ulock_wait2(5, word, 2 | 1ull << 40, 0, 0) >= 0);	/* all 64 bits count */
	FAILS(__ulock_wait2(99, word, 1, 0, 0), EINVAL);
	munmap(word, 4096);
}

static void thread_time(void)
{
	const uint64_t start = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID), wall = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	usleep(50000);
	const uint64_t slept = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - start;
	volatile double x = 1;
	while (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - wall < 150000000) x *= 1.0000001;
	const uint64_t worked = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - start;
	CHECK(slept < 20000000, "%llu", slept); CHECK(worked > 10000000 && worked < 150000000, "%llu", worked);
}

static void locked_memory(void)
{
	char *p = mmap(NULL, 65536, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
	CHECK_EQ(mlock(p, 65536), 0); p[65535] = 1; CHECK_EQ(munlock(p, 65536), 0);
	munmap(p, 65536);
	CHECK_EQ(munlockall(), 0);
}

int main(void)
{
	CASE(asynchronous_io); CASE(scattered_io); CASE(exchange_and_exclusive_rename); CASE(shared_memory);
	CASE(waiting_on_an_address); CASE(thread_time); CASE(locked_memory);
	return CHECK_DONE();
}
