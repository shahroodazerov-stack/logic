/* LINK: system */
/* Threads, locks, dispatch and clocks: POSIX, and libdispatch's and Mach's documented behaviour. */
#include <sys/wait.h>
#include <sys/event.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "check.h"

static double seconds(uint64_t ticks) { static mach_timebase_info_data_t t; if (!t.denom) mach_timebase_info(&t); return (double)ticks * t.numer / t.denom * 1e-9; }
static double now(void) { return seconds(mach_absolute_time()); }
static struct timespec from_now(double s) { struct timeval t; gettimeofday(&t, NULL); const double at = t.tv_sec + t.tv_usec * 1e-6 + s; return (struct timespec){ at, (at - (long)at) * 1e9 }; }

static pthread_key_t key;
static atomic_int destroyed, cleaned;
static void destructor(void *p) { atomic_fetch_add(&destroyed, (int)(intptr_t)p); }
static void cleanup(void *p) { atomic_fetch_add(&cleaned, 1); }
static void *specific(void *p) { pthread_setspecific(key, p); return p; }
static void *cancelled(void *p) { pthread_cleanup_push(cleanup, NULL); pthread_setspecific(key, (void *)100); for (;;) sleep(10); pthread_cleanup_pop(0); return NULL; }
static __thread int local = 5;
static void *own_local(void *p) { local += (int)(intptr_t)p; return (void *)(intptr_t)local; }
static void lifecycle(void)
{
	pthread_t t[50];
	void *r;
	pthread_key_create(&key, destructor);
	for (intptr_t i = 0; i < 50; i++) CHECK_EQ(pthread_create(&t[i], NULL, specific, (void *)i), 0);
	for (intptr_t i = 0; i < 50; i++) { CHECK_EQ(pthread_join(t[i], &r), 0); CHECK_EQ((intptr_t)r, i); }
	CHECK_EQ(atomic_load(&destroyed), 49 * 50 / 2);
	pthread_create(t, NULL, cancelled, NULL); usleep(20000);
	CHECK_EQ(pthread_cancel(t[0]), 0); CHECK_EQ(pthread_join(t[0], &r), 0); CHECK(r == PTHREAD_CANCELED); CHECK_EQ(atomic_load(&cleaned), 1); CHECK_EQ(atomic_load(&destroyed), 49 * 50 / 2 + 100);
	for (intptr_t i = 0; i < 10; i++) pthread_create(&t[i], NULL, own_local, (void *)i);
	for (intptr_t i = 0; i < 10; i++) { pthread_join(t[i], &r); CHECK_EQ((intptr_t)r, 5 + i); }
	CHECK_EQ(local, 5);
	pthread_attr_t a;
	size_t size;
	pthread_attr_init(&a); CHECK_EQ(pthread_attr_setstacksize(&a, 1 << 21), 0); CHECK_EQ(pthread_attr_getstacksize(&a, &size), 0); CHECK_EQ(size, 1 << 21);
	CHECK_EQ(pthread_attr_setstacksize(&a, 100), EINVAL);
	pthread_create(t, &a, specific, NULL); CHECK_EQ(pthread_get_stacksize_np(t[0]) >= 1 << 21, 1); pthread_join(t[0], NULL);
	CHECK_EQ(pthread_setname_np("main name"), 0);
	char name[64]; pthread_getname_np(pthread_self(), name, sizeof name); CHECK(!strcmp(name, "main name"));
}

static void *try_lock(void *m) { return (void *)(intptr_t)pthread_mutex_trylock(m); }
static void *try_read(void *l) { return (void *)(intptr_t)pthread_rwlock_tryrdlock(l); }
static void *unlock(void *m) { return (void *)(intptr_t)pthread_mutex_unlock(m); }
static intptr_t elsewhere(void *(*f)(void *), void *p) { pthread_t t; void *r; pthread_create(&t, NULL, f, p); pthread_join(t, &r); return (intptr_t)r; }
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static long counter; static int turn;
static void *counting(void *p) { for (int i = 0; i < 20000; i++) { pthread_mutex_lock(&mutex); counter++; pthread_mutex_unlock(&mutex); } return NULL; }
static void *ping(void *p) { const int me = (int)(intptr_t)p; for (int i = 0; i < 2000; i++) { pthread_mutex_lock(&mutex); while (turn % 3 != me) pthread_cond_wait(&cond, &mutex); turn++; pthread_cond_broadcast(&cond); pthread_mutex_unlock(&mutex); } return NULL; }
static void locks(void)
{
	pthread_mutexattr_t a; pthread_mutex_t m; pthread_t t[8];
	pthread_mutexattr_init(&a);
	pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE); pthread_mutex_init(&m, &a);
	CHECK_EQ(pthread_mutex_lock(&m), 0); CHECK_EQ(pthread_mutex_lock(&m), 0); CHECK_EQ(pthread_mutex_unlock(&m), 0);
	CHECK_EQ(elsewhere(try_lock, &m), EBUSY); CHECK_EQ(pthread_mutex_unlock(&m), 0); CHECK_EQ(pthread_mutex_unlock(&m), EPERM); pthread_mutex_destroy(&m);
	pthread_mutexattr_settype(&a, PTHREAD_MUTEX_ERRORCHECK); pthread_mutexattr_setprotocol(&a, PTHREAD_PRIO_INHERIT); pthread_mutex_init(&m, &a);
	CHECK_EQ(pthread_mutex_lock(&m), 0); CHECK_EQ(pthread_mutex_lock(&m), EDEADLK); CHECK_EQ(elsewhere(unlock, &m), EPERM); CHECK_EQ(pthread_mutex_unlock(&m), 0);
	for (int i = 0; i < 8; i++) pthread_create(&t[i], NULL, counting, NULL);
	for (int i = 0; i < 8; i++) pthread_join(t[i], NULL);
	CHECK_EQ(counter, 160000);
	for (intptr_t i = 0; i < 3; i++) pthread_create(&t[i], NULL, ping, (void *)i);
	for (int i = 0; i < 3; i++) pthread_join(t[i], NULL);
	CHECK_EQ(turn, 6000);
	pthread_mutex_lock(&mutex);
	const double before = now(); const struct timespec at = from_now(0.05), relative = { 0, 50000000 };
	CHECK_EQ(pthread_cond_timedwait(&cond, &mutex, &at), ETIMEDOUT); CHECK(now() - before > 0.045 && now() - before < 0.5, "%g", now() - before);
	CHECK_EQ(pthread_cond_timedwait_relative_np(&cond, &mutex, &relative), ETIMEDOUT); pthread_mutex_unlock(&mutex);
	pthread_rwlock_t rw = PTHREAD_RWLOCK_INITIALIZER;
	CHECK_EQ(pthread_rwlock_rdlock(&rw), 0); CHECK_EQ(pthread_rwlock_tryrdlock(&rw), 0); CHECK_EQ(pthread_rwlock_trywrlock(&rw), EBUSY); pthread_rwlock_unlock(&rw); pthread_rwlock_unlock(&rw);
	CHECK_EQ(pthread_rwlock_trywrlock(&rw), 0); CHECK_EQ(elsewhere(try_read, &rw), EBUSY); pthread_rwlock_unlock(&rw);
	semaphore_t s;
	CHECK_EQ(semaphore_create(mach_task_self(), &s, SYNC_POLICY_FIFO, 1), 0); CHECK_EQ(semaphore_wait(s), 0);
	CHECK_EQ(semaphore_timedwait(s, (mach_timespec_t){ 0, 20000000 }), KERN_OPERATION_TIMED_OUT); semaphore_signal(s); CHECK_EQ(semaphore_wait(s), 0); semaphore_destroy(mach_task_self(), s);
	sem_t *n = sem_open("/guest-threads", O_CREAT | O_EXCL, 0600, 1);
	CHECK(n != SEM_FAILED); if (n != SEM_FAILED) { CHECK_EQ(sem_wait(n), 0); CHECK_EQ(sem_trywait(n), -1); CHECK_EQ(errno, EAGAIN); sem_post(n); CHECK_EQ(sem_trywait(n), 0); sem_close(n); CHECK_EQ(sem_unlink("/guest-threads"), 0); }
}

static pthread_mutex_t wm = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t wc = PTHREAD_COND_INITIALIZER; static int turn;
static void *alternate(void *p)
{
	pthread_mutex_lock(&wm);
	for (int i = 0; i < 40; i++) { while (turn % 2 == 0) pthread_cond_wait(&wc, &wm); turn++; pthread_cond_signal(&wc); }
	pthread_mutex_unlock(&wm); return NULL;
}
static void timeouts_end_with_their_wait(void)
{
	/* waits that end in time leave nothing behind that could end later ones, which have no timeout */
	pthread_t t; pthread_create(&t, NULL, alternate, NULL); int timed = 0, untimed = 0;
	pthread_mutex_lock(&wm);
	for (int i = 0; i < 40; i++)
	{
		struct timeval n; gettimeofday(&n, NULL); struct timespec at = { n.tv_sec, n.tv_usec * 1000 + 30000000 }; if (at.tv_nsec >= 1000000000) { at.tv_sec++; at.tv_nsec -= 1000000000; }
		turn++; pthread_cond_signal(&wc);
		while (turn % 2) timed += pthread_cond_timedwait(&wc, &wm, &at) != 0;
	}
	pthread_mutex_unlock(&wm); pthread_join(t, NULL);
	dispatch_semaphore_t s = dispatch_semaphore_create(0); pthread_cond_t c = PTHREAD_COND_INITIALIZER; __block int go = 0; pthread_cond_t *cp = &c;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 80 * NSEC_PER_MSEC), dispatch_get_global_queue(0, 0), ^{ pthread_mutex_lock(&wm); go = 1; pthread_cond_signal(cp); pthread_mutex_unlock(&wm); dispatch_semaphore_signal(s); });
	pthread_mutex_lock(&wm); while (!go) untimed += pthread_cond_wait(&c, &wm) != 0; pthread_mutex_unlock(&wm); dispatch_semaphore_wait(s, DISPATCH_TIME_FOREVER);
	CHECK_EQ(timed, 0); CHECK_EQ(untimed, 0);
}

static void queues(void)
{
	dispatch_queue_t serial = dispatch_queue_create("s", NULL), many = dispatch_queue_create("c", DISPATCH_QUEUE_CONCURRENT);
	__block int order = 0, wrong = 0;
	for (int i = 0; i < 5000; i++) dispatch_async(serial, ^{ if (order++ != i) wrong++; });
	dispatch_sync(serial, ^{}); CHECK_EQ(order, 5000); CHECK_EQ(wrong, 0);
	/* a barrier runs alone, after what came before it */
	__block atomic_int inside = 0, seen = 0, broken = 0;
	for (int round = 0; round < 50; round++) {
		for (int i = 0; i < 20; i++) dispatch_async(many, ^{ atomic_fetch_add(&inside, 1); atomic_fetch_add(&seen, 1); sched_yield(); atomic_fetch_sub(&inside, 1); });
		dispatch_barrier_async(many, ^{ if (atomic_load(&inside) || atomic_load(&seen) != 20 * (round + 1)) atomic_fetch_add(&broken, 1); }); }
	dispatch_barrier_sync(many, ^{}); CHECK_EQ(atomic_load(&broken), 0); CHECK_EQ(atomic_load(&seen), 1000);
	/* blocked workers do not stop others: far more waiters than processors */
	dispatch_semaphore_t gate = dispatch_semaphore_create(0); dispatch_group_t g = dispatch_group_create();
	for (int i = 0; i < 40; i++) dispatch_group_async(g, many, ^{ dispatch_semaphore_wait(gate, DISPATCH_TIME_FOREVER); });
	dispatch_group_async(g, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{ for (int i = 0; i < 40; i++) dispatch_semaphore_signal(gate); });
	CHECK_EQ(dispatch_group_wait(g, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC)), 0);
	static long sums[1000]; long *sum = sums; dispatch_apply(1000, many, ^(size_t i) { sum[i] = i * i; }); long total = 0; for (int i = 0; i < 1000; i++) total += sum[i]; CHECK_EQ(total, 332833500);
	dispatch_suspend(serial); __block int ran = 0; dispatch_async(serial, ^{ ran = 1; }); usleep(30000); CHECK_EQ(ran, 0); dispatch_resume(serial); dispatch_sync(serial, ^{}); CHECK_EQ(ran, 1);
	static dispatch_once_t once; static atomic_int times; dispatch_apply(100, many, ^(size_t i) { dispatch_once(&once, ^{ usleep(1000); atomic_fetch_add(&times, 1); }); if (atomic_load(&times) != 1) atomic_fetch_add(&broken, 1); }); CHECK_EQ(atomic_load(&broken), 0);
	__block int notified = 0; dispatch_group_enter(g); dispatch_group_notify(g, serial, ^{ notified = 1; }); dispatch_sync(serial, ^{}); CHECK_EQ(notified, 0); dispatch_group_leave(g); usleep(50000); dispatch_sync(serial, ^{}); CHECK_EQ(notified, 1);
	/* the same few threads serve any number of requests */
	dispatch_semaphore_t served = dispatch_semaphore_create(0);
	for (int i = 0; i < 20000; i++) { dispatch_async(dispatch_get_global_queue(0, 0), ^{ dispatch_semaphore_signal(served); }); dispatch_semaphore_wait(served, DISPATCH_TIME_FOREVER); }
	CHECK_EQ(dispatch_semaphore_wait(served, DISPATCH_TIME_NOW) != 0, 1);
	dispatch_block_t b = dispatch_block_create(0, ^{ notified = 2; }); dispatch_block_cancel(b); dispatch_sync(serial, b); CHECK_EQ(notified, 1); CHECK(dispatch_block_testcancel(b));
}

static void sources(void)
{
	dispatch_queue_t q = dispatch_queue_create("t", NULL);
	dispatch_source_t t = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, DISPATCH_TIMER_STRICT, q);
	__block int fires = 0, late = 0, cancels = 0; const double begin = now();
	dispatch_source_set_timer(t, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_MSEC), 10 * NSEC_PER_MSEC, 0);
	dispatch_source_set_event_handler(t, ^{ fires += dispatch_source_get_data(t); if (now() - begin < 0.0099 + fires * 0.01) late = -1; });
	dispatch_source_set_cancel_handler(t, ^{ cancels++; }); dispatch_resume(t); usleep(320000); dispatch_source_cancel(t);
	dispatch_sync(q, ^{}); const int at = fires; CHECK(at >= 25 && at <= 32, "%d", at); CHECK_EQ(late, 0); usleep(50000); CHECK_EQ(fires, at); CHECK_EQ(cancels, 1);
	int fds[2]; pipe(fds); int *fd = fds; __block int bytes = 0; dispatch_source_t r = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, fd[0], 0, q);
	dispatch_source_set_event_handler(r, ^{ char x[64]; bytes += read(fd[0], x, sizeof x); }); dispatch_resume(r); for (int i = 0; i < 10; i++) { write(fd[1], "12345", 5); usleep(3000); } usleep(30000); dispatch_sync(q, ^{}); CHECK_EQ(bytes, 50); dispatch_source_cancel(r);
	signal(SIGUSR1, SIG_IGN); __block int signals = 0; dispatch_source_t s = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGUSR1, 0, q);
	dispatch_source_set_event_handler(s, ^{ signals += dispatch_source_get_data(s); }); dispatch_resume(s); usleep(20000); kill(getpid(), SIGUSR1); usleep(50000); dispatch_sync(q, ^{}); CHECK_EQ(signals, 1); dispatch_source_cancel(s);
	dispatch_source_t d = dispatch_source_create(DISPATCH_SOURCE_TYPE_DATA_ADD, 0, 0, q); __block long added = 0; dispatch_source_set_event_handler(d, ^{ added += dispatch_source_get_data(d); }); dispatch_resume(d);
	dispatch_apply(1000, dispatch_get_global_queue(0, 0), ^(size_t i) { dispatch_source_merge_data(d, i); }); usleep(30000); dispatch_sync(q, ^{}); CHECK_EQ(added, 499500); dispatch_source_cancel(d);
}

static void clocks(void)
{
	uint64_t last = 0; int back = 0; for (int i = 0; i < 200000; i++) { const uint64_t t = mach_absolute_time(); back += t < last; last = t; } CHECK_EQ(back, 0);
	const double a = now(); const uint64_t c = mach_continuous_time(), up = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), raw = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW); struct timeval w; gettimeofday(&w, NULL); usleep(300000);
	const double d = now() - a; struct timeval w2; gettimeofday(&w2, NULL); CHECK(d >= 0.3 && d < 0.6, "%g", d);
	CHECK_NEAR(seconds(mach_continuous_time() - c), d, 0.005); CHECK_NEAR((clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - up) * 1e-9, d, 0.005); CHECK_NEAR((clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) - raw) * 1e-9, d, 0.005); CHECK_NEAR(w2.tv_sec - w.tv_sec + (w2.tv_usec - w.tv_usec) * 1e-6, d, 0.01);
	CHECK_NEAR(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) * 1e-9, now(), 0.001);
	const uint64_t deadline = mach_absolute_time() + (uint64_t)(0.05 / seconds(1)); CHECK_EQ(mach_wait_until(deadline), 0); CHECK(mach_absolute_time() >= deadline && seconds(mach_absolute_time() - deadline) < 0.1);
	dispatch_semaphore_t s = dispatch_semaphore_create(0); const double b = now(); CHECK(dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC)) != 0); CHECK(now() - b >= 0.05 && now() - b < 0.2, "%g", now() - b);
	CHECK(dispatch_semaphore_wait(s, dispatch_walltime(NULL, 50 * NSEC_PER_MSEC)) != 0); CHECK(now() - b >= 0.1 && now() - b < 0.4);
}

static atomic_int stop; static void *load(void *p) { while (!atomic_load(&stop)); return NULL; }
static double tail; static void *periodic(void *p)
{
	const uint32_t ms = 1e-3 / seconds(1); thread_time_constraint_policy_data_t c = { ms, ms / 4, ms, 1 };
	CHECK_EQ(thread_policy_set(mach_thread_self(), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&c, THREAD_TIME_CONSTRAINT_POLICY_COUNT), 0);
	thread_time_constraint_policy_data_t got; mach_msg_type_number_t n = THREAD_TIME_CONSTRAINT_POLICY_COUNT; boolean_t def = 0; CHECK_EQ(thread_policy_get(mach_thread_self(), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&got, &n, &def), 0); CHECK(!def && got.period == ms && got.computation == ms / 4);
	uint64_t next = mach_absolute_time(); static double late[2000]; for (int i = 0; i < 2000; i++) { next += ms; mach_wait_until(next); late[i] = seconds(mach_absolute_time() - next); }
	for (int i = 0; i < 2000; i++) tail += late[i] > 0.003; return NULL;
}
static void real_time(void)
{
	pthread_t t, l[16]; const int n = sysconf(_SC_NPROCESSORS_ONLN) < 16 ? sysconf(_SC_NPROCESSORS_ONLN) : 16;
	for (int i = 0; i < n; i++) pthread_create(&l[i], NULL, load, NULL);
	pthread_create(&t, NULL, periodic, NULL); pthread_join(t, NULL); atomic_store(&stop, 1); for (int i = 0; i < n; i++) pthread_join(l[i], NULL);
	CHECK(tail <= 40, "%g of 2000 wakeups over 3 ms late on a loaded machine", tail);	/* measured, not promised */
}

static volatile int handled;
static void on_signal(int n) { handled += n == SIGUSR2 || n == SIGCHLD; }
static double now2(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) * 1e-9; }
static void signal_events(void)
{
	/* EVFILT_SIGNAL sees each signal whatever the program does with it, and changes nothing about that */
	const int kq = kqueue();
	struct kevent e;
	const struct timespec soon = { 1, 0 }, now = { 0, 0 };
	signal(SIGUSR1, SIG_IGN); signal(SIGUSR2, on_signal);
	const int numbers[] = { SIGUSR1, SIGUSR2, SIGWINCH };
	for (int i = 0; i < 3; i++)
	{
		EV_SET(&e, numbers[i], EVFILT_SIGNAL, EV_ADD, 0, 0, &e); CHECK_EQ(kevent(kq, &e, 1, NULL, 0, NULL), 0);
		handled = 0;
		CHECK_EQ(kevent(kq, NULL, 0, &e, 1, &now), 0);
		for (int k = 0; k < 3; k++) kill(getpid(), numbers[i]);
		CHECK_EQ(kevent(kq, NULL, 0, &e, 1, &soon), 1); CHECK_EQ(e.ident, numbers[i]); CHECK_EQ(e.filter, EVFILT_SIGNAL); CHECK_EQ(e.data, 3);
		CHECK_EQ(handled, i == 1 ? 3 : 0);
		CHECK_EQ(kevent(kq, NULL, 0, &e, 1, &now), 0);
		EV_SET(&e, numbers[i], EVFILT_SIGNAL, EV_DELETE, 0, 0, NULL); CHECK_EQ(kevent(kq, &e, 1, NULL, 0, NULL), 0);
		kill(getpid(), numbers[i]); CHECK_EQ(kevent(kq, NULL, 0, &e, 1, &now), 0); CHECK_EQ(handled, i == 1 ? 4 : 0);
	}
	void (*const ways[])(int) = { SIG_DFL, on_signal, SIG_IGN };
	EV_SET(&e, SIGCHLD, EVFILT_SIGNAL, EV_ADD, 0, 0, NULL); CHECK_EQ(kevent(kq, &e, 1, NULL, 0, NULL), 0);
	for (int i = 0; i < 3; i++)
	{
		int status = 0;
		signal(SIGCHLD, ways[i]); handled = 0;
		const pid_t child = fork(); if (!child) _exit(3);
		CHECK_EQ(kevent(kq, NULL, 0, &e, 1, &soon), 1); CHECK_EQ(e.ident, SIGCHLD); CHECK_EQ(handled, i == 1);
		CHECK_EQ(waitpid(child, &status, 0), i == 2 ? -1 : child); CHECK_EQ(WEXITSTATUS(status), i == 2 ? 0 : 3);	/* no zombie when ignored */
	}
	signal(SIGCHLD, SIG_DFL);
	/* timeouts are never cut short */
	for (int us = 100; us < 6000; us += 370) { const struct timespec w = { 0, us * 1000 }; const double t = now2(); CHECK_EQ(kevent(kq, NULL, 0, &e, 1, &w), 0); CHECK(now2() - t >= us * 1e-6, "%d", us); }
	close(kq);
	/* blocked ones too */
	const int kq2 = kqueue(); sigset_t set; sigemptyset(&set); sigaddset(&set, SIGUSR1); signal(SIGUSR1, on_signal); sigprocmask(SIG_BLOCK, &set, NULL);
	EV_SET(&e, SIGUSR1, EVFILT_SIGNAL, EV_ADD, 0, 0, NULL); CHECK_EQ(kevent(kq2, &e, 1, NULL, 0, NULL), 0); kill(getpid(), SIGUSR1); CHECK_EQ(kevent(kq2, NULL, 0, &e, 1, &soon), 1); CHECK_EQ(e.data, 1); close(kq2);
}

int main(void)
{
	CASE(lifecycle); CASE(locks); CASE(timeouts_end_with_their_wait); CASE(queues); CASE(sources); CASE(signal_events); CASE(clocks); CASE(real_time);
	return CHECK_DONE();
}
