/* LINK: system */
/* Socket addresses in the BSD layout: optional, truncated to the caller's buffer, reported in full. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stddef.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "check.h"

static void inet_addresses(void)
{
	int l = socket(AF_INET, SOCK_STREAM, 0), c = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = { sizeof a, AF_INET, 0, { htonl(INADDR_LOOPBACK) } }, b;
	socklen_t n = sizeof a;
	CHECK_EQ(bind(l, (struct sockaddr *)&a, sizeof a), 0); CHECK_EQ(listen(l, 4), 0);
	CHECK_EQ(getsockname(l, (struct sockaddr *)&a, &n), 0); CHECK_EQ(n, sizeof a); CHECK_EQ(a.sin_len, sizeof a); CHECK_EQ(a.sin_family, AF_INET); CHECK(a.sin_port != 0);
	CHECK_EQ(connect(c, (struct sockaddr *)&a, sizeof a), 0);
	unsigned char room[8]; memset(room, 0xee, sizeof room); n = 4;
	int s = accept(l, (struct sockaddr *)room, &n);
	CHECK(s >= 0); CHECK_EQ(n, sizeof a); CHECK_EQ(room[0], sizeof a); CHECK_EQ(room[1], AF_INET);
	for (int i = 4; i < 8; i++) CHECK_EQ(room[i], 0xee);
	n = sizeof b; CHECK_EQ(getpeername(c, (struct sockaddr *)&b, &n), 0); CHECK_EQ(b.sin_port, a.sin_port); CHECK_EQ(b.sin_addr.s_addr, htonl(INADDR_LOOPBACK));
	close(s); close(c);
	c = socket(AF_INET, SOCK_STREAM, 0); connect(c, (struct sockaddr *)&a, sizeof a);
	CHECK((s = accept(l, NULL, NULL)) >= 0);
	close(s); close(c); close(l);
}

static void datagrams(void)
{
	int r = socket(AF_INET, SOCK_DGRAM, 0), t = socket(AF_INET, SOCK_DGRAM, 0);
	struct sockaddr_in a = { sizeof a, AF_INET, 0, { htonl(INADDR_LOOPBACK) } }, from, mine = a;
	socklen_t n = sizeof a;
	char text[16];
	bind(r, (struct sockaddr *)&a, sizeof a); getsockname(r, (struct sockaddr *)&a, &n);
	bind(t, (struct sockaddr *)&mine, sizeof mine); getsockname(t, (struct sockaddr *)&mine, &n);
	errno = 0; CHECK_EQ(recvfrom(r, text, sizeof text, MSG_DONTWAIT, NULL, NULL), -1); CHECK_EQ(errno, EAGAIN);
	CHECK_EQ(sendto(t, "hello", 5, 0, (struct sockaddr *)&a, sizeof a), 5);
	n = sizeof from; CHECK_EQ(recvfrom(r, text, sizeof text, MSG_PEEK, (struct sockaddr *)&from, &n), 5); CHECK_EQ(n, sizeof from); CHECK_EQ(from.sin_family, AF_INET); CHECK_EQ(from.sin_port, mine.sin_port);
	struct iovec v = { text, sizeof text };
	struct msghdr m = { &from, sizeof from, &v, 1 };
	memset(&from, 0, sizeof from); CHECK_EQ(recvmsg(r, &m, 0), 5); CHECK_EQ(from.sin_len, sizeof from); CHECK_EQ(from.sin_family, AF_INET); CHECK_EQ(from.sin_port, mine.sin_port); CHECK(!memcmp(text, "hello", 5));
	v.iov_len = 3; m.msg_name = &a; m.msg_namelen = sizeof a; CHECK_EQ(sendmsg(t, &m, 0), 3);
	m.msg_name = NULL; m.msg_namelen = 0; CHECK_EQ(recvmsg(r, &m, 0), 3);
	close(r); close(t);
}

static void local_paths(void)
{
	struct sockaddr_un a = { 0, AF_UNIX }, b;
	snprintf(a.sun_path, sizeof a.sun_path, "/tmp/guest-sockets.%d", getpid()); a.sun_len = SUN_LEN(&a);
	unlink(a.sun_path);
	int l = socket(AF_UNIX, SOCK_STREAM, 0), c = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK_EQ(bind(l, (struct sockaddr *)&a, sizeof a), 0); CHECK_EQ(listen(l, 4), 0); CHECK_EQ(connect(c, (struct sockaddr *)&a, sizeof a), 0);
	fcntl(l, F_SETFL, O_NONBLOCK);
	socklen_t n = sizeof b; int s = accept(l, (struct sockaddr *)&b, &n);
	CHECK(s >= 0); CHECK_EQ(b.sun_family, AF_UNIX); CHECK_EQ(n, 16); CHECK_EQ(b.sun_path[0], 0);
	CHECK(fcntl(s, F_GETFL) & O_NONBLOCK);
	n = sizeof b; memset(&b, 1, sizeof b); CHECK_EQ(getpeername(c, (struct sockaddr *)&b, &n), 0); CHECK_EQ(b.sun_family, AF_UNIX); CHECK(!strncmp(b.sun_path, a.sun_path, strlen(a.sun_path)) || !strncmp(b.sun_path, "/private/tmp", 12), "%.40s", b.sun_path);
	errno = 0; CHECK_EQ(accept(l, NULL, NULL), -1); CHECK_EQ(errno, EAGAIN);
	n = sizeof b; errno = 0; CHECK_EQ(getpeername(l, (struct sockaddr *)&b, &n), -1); CHECK_EQ(errno, ENOTCONN);
	close(s); close(c); close(l); unlink(a.sun_path);
}

int main(void) { CASE(inet_addresses); CASE(datagrams); CASE(local_paths); return CHECK_DONE(); }
