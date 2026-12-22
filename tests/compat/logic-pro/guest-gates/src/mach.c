/* LINK: system */
/* Mach ports, rights, out-of-line memory, notifications, exceptions and VM, as documented in
 * the Mach 3 kernel interfaces manual pages shipped with XNU's public headers. */
#include <errno.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mach/notify.h>
#include <pthread.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include "check.h"

#define SELF mach_task_self()
typedef struct { mach_msg_header_t h; int value; mach_msg_trailer_t t; char room[64]; /* the notifications are longer than ours */ } Simple;
#define SENT ((mach_msg_size_t)__builtin_offsetof(Simple, t))
typedef struct { mach_msg_header_t h; mach_msg_body_t b; mach_msg_port_descriptor_t port; mach_msg_ool_descriptor_t ool; mach_msg_trailer_t t; char room[64]; } Complex;

static mach_port_t receive_right(void)
{
	mach_port_t p = 0;
	CHECK_EQ(mach_port_allocate(SELF, MACH_PORT_RIGHT_RECEIVE, &p), KERN_SUCCESS);
	return p;
}
static mach_port_urefs_t refs(mach_port_t p, mach_port_right_t right)
{
	mach_port_urefs_t n = 0;
	return mach_port_get_refs(SELF, p, right, &n) ? 0 : n;
}
static kern_return_t send(mach_port_t to, int disposition, mach_port_t reply, int value, mach_msg_timeout_t timeout)
{
	Simple m = { { MACH_MSGH_BITS(disposition, reply ? MACH_MSG_TYPE_MAKE_SEND_ONCE : 0), SENT, to, reply, 0, 77 }, value };
	return mach_msg(&m.h, MACH_SEND_MSG | MACH_SEND_TIMEOUT, m.h.msgh_size, 0, 0, timeout, 0);
}
static kern_return_t receive(mach_port_t from, Simple *m, mach_msg_timeout_t timeout)
{
	return mach_msg(&m->h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof *m, from, timeout, 0);
}

static void rights(void)
{
	mach_port_t p = receive_right();
	mach_port_type_t type = 0;
	CHECK_EQ(refs(p, MACH_PORT_RIGHT_RECEIVE), 1);
	CHECK_EQ(mach_port_insert_right(SELF, p, p, MACH_MSG_TYPE_MAKE_SEND), KERN_SUCCESS);
	CHECK_EQ(mach_port_type(SELF, p, &type), KERN_SUCCESS);
	CHECK_EQ(type & (MACH_PORT_TYPE_SEND | MACH_PORT_TYPE_RECEIVE), MACH_PORT_TYPE_SEND | MACH_PORT_TYPE_RECEIVE);
	CHECK_EQ(mach_port_mod_refs(SELF, p, MACH_PORT_RIGHT_SEND, 3), KERN_SUCCESS);
	CHECK_EQ(refs(p, MACH_PORT_RIGHT_SEND), 4);
	CHECK_EQ(mach_port_deallocate(SELF, p), KERN_SUCCESS);
	CHECK_EQ(refs(p, MACH_PORT_RIGHT_SEND), 3);
	CHECK_EQ(mach_port_mod_refs(SELF, p, MACH_PORT_RIGHT_SEND, -4), KERN_INVALID_VALUE);
	CHECK_EQ(mach_port_mod_refs(SELF, p, MACH_PORT_RIGHT_RECEIVE, -1), KERN_SUCCESS);
	CHECK_EQ(refs(p, MACH_PORT_RIGHT_DEAD_NAME), 3);
	CHECK_EQ(mach_port_mod_refs(SELF, p, MACH_PORT_RIGHT_DEAD_NAME, -3), KERN_SUCCESS);
	CHECK_EQ(mach_port_type(SELF, p, &type), KERN_INVALID_NAME);
	CHECK_EQ(mach_port_deallocate(SELF, 0xdead03), KERN_INVALID_NAME);
}

static void messages(void)
{
	mach_port_t p = receive_right(), reply = receive_right();
	Simple m;
	for (int i = 0; i < 3; i++) CHECK_EQ(send(p, MACH_MSG_TYPE_MAKE_SEND, reply, i, 1000), KERN_SUCCESS);
	for (int i = 0; i < 3; i++)
	{
		CHECK_EQ(receive(p, &m, 1000), KERN_SUCCESS);
		CHECK_EQ(m.value, i); CHECK_EQ(m.h.msgh_id, 77); CHECK_EQ(m.h.msgh_local_port, p); CHECK_EQ(m.h.msgh_size, SENT);
		CHECK_EQ(MACH_MSGH_BITS_REMOTE(m.h.msgh_bits), MACH_MSG_TYPE_PORT_SEND_ONCE);
		CHECK_EQ(refs(m.h.msgh_remote_port, MACH_PORT_RIGHT_SEND_ONCE), 1);
		const mach_port_t once = m.h.msgh_remote_port;
		CHECK_EQ(send(once, MACH_MSG_TYPE_MOVE_SEND_ONCE, 0, 100 + i, 1000), KERN_SUCCESS);
		mach_port_type_t type;
		CHECK_EQ(mach_port_type(SELF, once, &type), KERN_INVALID_NAME);
		CHECK_EQ(receive(reply, &m, 1000), KERN_SUCCESS); CHECK_EQ(m.value, 100 + i);
	}
	CHECK_EQ(receive(p, &m, 0), MACH_RCV_TIMED_OUT);
	CHECK_EQ(receive(p, &m, 50), MACH_RCV_TIMED_OUT);
	CHECK_EQ(receive(0xdead03, &m, 0), MACH_RCV_INVALID_NAME);
	CHECK_EQ(send(0xdead03, MACH_MSG_TYPE_COPY_SEND, 0, 0, 0), MACH_SEND_INVALID_DEST);
	/* too large stays queued when asked to */
	CHECK_EQ(send(p, MACH_MSG_TYPE_MAKE_SEND, 0, 9, 0), KERN_SUCCESS);
	mach_msg_header_t small;
	CHECK_EQ(mach_msg(&small, MACH_RCV_MSG | MACH_RCV_LARGE | MACH_RCV_TIMEOUT, 0, sizeof small, p, 0, 0), MACH_RCV_TOO_LARGE);
	CHECK_EQ(small.msgh_size, SENT);
	CHECK_EQ(receive(p, &m, 0), KERN_SUCCESS); CHECK_EQ(m.value, 9);
	/* the queue limit blocks senders */
	mach_port_limits_t limit = { 2 };
	CHECK_EQ(mach_port_set_attributes(SELF, p, MACH_PORT_LIMITS_INFO, (mach_port_info_t)&limit, MACH_PORT_LIMITS_INFO_COUNT), KERN_SUCCESS);
	mach_port_insert_right(SELF, p, p, MACH_MSG_TYPE_MAKE_SEND);
	CHECK_EQ(send(p, MACH_MSG_TYPE_COPY_SEND, 0, 1, 0), KERN_SUCCESS); CHECK_EQ(send(p, MACH_MSG_TYPE_COPY_SEND, 0, 2, 0), KERN_SUCCESS);
	CHECK_EQ(send(p, MACH_MSG_TYPE_COPY_SEND, 0, 3, 20), MACH_SEND_TIMED_OUT);
	mach_port_status_t status;
	mach_msg_type_number_t n = MACH_PORT_RECEIVE_STATUS_COUNT;
	CHECK_EQ(mach_port_get_attributes(SELF, p, MACH_PORT_RECEIVE_STATUS, (mach_port_info_t)&status, &n), KERN_SUCCESS);
	CHECK_EQ(status.mps_msgcount, 2); CHECK_EQ(status.mps_qlimit, 2);
	mach_port_destroy(SELF, p); mach_port_destroy(SELF, reply);
}

static void port_sets(void)
{
	mach_port_t set = 0, a = receive_right(), b = receive_right();
	Simple m;
	CHECK_EQ(mach_port_allocate(SELF, MACH_PORT_RIGHT_PORT_SET, &set), KERN_SUCCESS);
	CHECK_EQ(mach_port_move_member(SELF, a, set), KERN_SUCCESS); CHECK_EQ(mach_port_move_member(SELF, b, set), KERN_SUCCESS);
	send(b, MACH_MSG_TYPE_MAKE_SEND, 0, 5, 0);
	CHECK_EQ(receive(set, &m, 1000), KERN_SUCCESS); CHECK_EQ(m.h.msgh_local_port, b); CHECK_EQ(m.value, 5);
	CHECK_EQ(mach_port_move_member(SELF, b, 0), KERN_SUCCESS);
	send(b, MACH_MSG_TYPE_MAKE_SEND, 0, 6, 0);
	CHECK_EQ(receive(set, &m, 0), MACH_RCV_TIMED_OUT); CHECK_EQ(receive(b, &m, 0), KERN_SUCCESS);
	mach_port_destroy(SELF, set); mach_port_destroy(SELF, a); mach_port_destroy(SELF, b);
}

static void descriptors(void)
{
	mach_port_t p = receive_right(), carried = receive_right();
	enum { Size = 5 * 4096 + 123 };
	vm_address_t out = 0;
	CHECK_EQ(vm_allocate(SELF, &out, Size, VM_FLAGS_ANYWHERE), KERN_SUCCESS);
	for (int i = 0; i < Size; i++) ((char *)out)[i] = i * 7;
	Complex m = { { MACH_MSGH_BITS_COMPLEX | MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0), offsetof(Complex, t), p, 0, 0, 3 }, { 2 } };
	m.port = (mach_msg_port_descriptor_t){ .name = carried, .disposition = MACH_MSG_TYPE_MAKE_SEND, .type = MACH_MSG_PORT_DESCRIPTOR };
	m.ool = (mach_msg_ool_descriptor_t){ .address = (void *)out, .size = Size, .deallocate = true, .copy = MACH_MSG_VIRTUAL_COPY, .type = MACH_MSG_OOL_DESCRIPTOR };
	CHECK_EQ(mach_msg(&m.h, MACH_SEND_MSG, m.h.msgh_size, 0, 0, 0, 0), KERN_SUCCESS);
	memset(&m, 0, sizeof m);
	CHECK_EQ(mach_msg(&m.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof m, p, 1000, 0), KERN_SUCCESS);
	CHECK(m.h.msgh_bits & MACH_MSGH_BITS_COMPLEX); CHECK_EQ(m.b.msgh_descriptor_count, 2);
	CHECK_EQ(m.port.name, carried); CHECK_EQ(refs(carried, MACH_PORT_RIGHT_SEND), 1); CHECK_EQ(m.port.disposition, MACH_MSG_TYPE_PORT_SEND);
	CHECK_EQ(m.ool.size, Size);
	int wrong = 0;
	for (int i = 0; i < Size; i++) wrong += ((char *)m.ool.address)[i] != (char)(i * 7);
	CHECK_EQ(wrong, 0);
	((char *)m.ool.address)[0] = 1;	/* ours to write */
	CHECK_EQ(vm_deallocate(SELF, (vm_address_t)m.ool.address, Size), KERN_SUCCESS);
	/* a right that is not there makes the send fail, and nothing arrives */
	m.h = (mach_msg_header_t){ MACH_MSGH_BITS_COMPLEX | MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0), offsetof(Complex, ool), p, 0, 0, 3 };
	m.b.msgh_descriptor_count = 1;
	m.port = (mach_msg_port_descriptor_t){ .name = 0xdead03, .disposition = MACH_MSG_TYPE_COPY_SEND, .type = MACH_MSG_PORT_DESCRIPTOR };
	CHECK_EQ(mach_msg(&m.h, MACH_SEND_MSG, m.h.msgh_size, 0, 0, 0, 0), MACH_SEND_INVALID_RIGHT);
	Simple s;
	CHECK_EQ(receive(p, &s, 0), MACH_RCV_TIMED_OUT);
	mach_port_destroy(SELF, p); mach_port_deallocate(SELF, carried); mach_port_destroy(SELF, carried);
}

static void notifications(void)
{
	mach_port_t p = receive_right(), n = receive_right(), old = 1;
	mach_port_insert_right(SELF, p, p, MACH_MSG_TYPE_MAKE_SEND);
	CHECK_EQ(mach_port_request_notification(SELF, p, MACH_NOTIFY_NO_SENDERS, 1, n, MACH_MSG_TYPE_MAKE_SEND_ONCE, &old), KERN_SUCCESS);
	CHECK_EQ(old, 0);
	Simple m;
	CHECK_EQ(receive(n, &m, 0), MACH_RCV_TIMED_OUT);
	mach_port_deallocate(SELF, p);
	CHECK_EQ(receive(n, &m, 1000), KERN_SUCCESS); CHECK_EQ(m.h.msgh_id, MACH_NOTIFY_NO_SENDERS);
	mach_port_insert_right(SELF, p, p, MACH_MSG_TYPE_MAKE_SEND);
	CHECK_EQ(mach_port_request_notification(SELF, p, MACH_NOTIFY_DEAD_NAME, 0, n, MACH_MSG_TYPE_MAKE_SEND_ONCE, &old), KERN_SUCCESS);
	mach_port_mod_refs(SELF, p, MACH_PORT_RIGHT_RECEIVE, -1);
	union { mach_dead_name_notification_t d; char room[128]; } d;
	CHECK_EQ(mach_msg(&d.d.not_header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof d, n, 1000, 0), KERN_SUCCESS);
	CHECK_EQ(d.d.not_header.msgh_id, MACH_NOTIFY_DEAD_NAME); CHECK_EQ(d.d.not_port, p);
	/* a send-once right given up unused says so */
	mach_port_t once;
	mach_msg_type_name_t type;
	mach_port_t q = receive_right();
	CHECK_EQ(mach_port_extract_right(SELF, q, MACH_MSG_TYPE_MAKE_SEND_ONCE, &once, &type), KERN_SUCCESS);
	mach_port_deallocate(SELF, once);
	CHECK_EQ(receive(q, &m, 1000), KERN_SUCCESS); CHECK_EQ(m.h.msgh_id, MACH_NOTIFY_SEND_ONCE);
	mach_port_destroy(SELF, p); mach_port_destroy(SELF, n); mach_port_destroy(SELF, q);
}

static void memory(void)
{
	mach_vm_address_t a = 0;
	CHECK_EQ(mach_vm_allocate(SELF, &a, 3 * vm_page_size, VM_FLAGS_ANYWHERE), KERN_SUCCESS);
	CHECK_EQ(a % vm_page_size, 0);
	for (size_t i = 0; i < 3 * vm_page_size; i += 512) CHECK_EQ(((char *)a)[i], 0);
	CHECK_EQ(mach_vm_protect(SELF, a + vm_page_size, vm_page_size, false, VM_PROT_READ), KERN_SUCCESS);
	mach_vm_address_t at = a + vm_page_size;
	mach_vm_size_t size = 0;
	vm_region_basic_info_data_64_t info;
	mach_msg_type_number_t n = VM_REGION_BASIC_INFO_COUNT_64;
	mach_port_t object;
	CHECK_EQ(mach_vm_region(SELF, &at, &size, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info, &n, &object), KERN_SUCCESS);
	CHECK_EQ(at, a + vm_page_size); CHECK_EQ(size, vm_page_size); CHECK_EQ(info.protection, VM_PROT_READ);
	const char text[] = "through the kernel";
	CHECK_EQ(mach_vm_write(SELF, a, (vm_offset_t)text, sizeof text), KERN_SUCCESS); CHECK(!strcmp((char *)a, text));
	char back[sizeof text];
	mach_vm_size_t got = 0;
	CHECK_EQ(mach_vm_read_overwrite(SELF, a, sizeof text, (mach_vm_address_t)back, &got), KERN_SUCCESS); CHECK(!strcmp(back, text)); CHECK_EQ(got, sizeof text);
	CHECK_EQ(madvise((void *)a, vm_page_size, MADV_DONTNEED), 0); CHECK(!strcmp((char *)a, text));	/* only a hint, unlike MADV_FREE */
	CHECK_EQ(madvise((void *)a, vm_page_size, 77), -1);
	CHECK_EQ(mach_vm_write(SELF, a + vm_page_size, (vm_offset_t)text, sizeof text), KERN_PROTECTION_FAILURE);
	mach_vm_address_t twin = 0;
	vm_prot_t cur, max;
	CHECK_EQ(mach_vm_remap(SELF, &twin, vm_page_size, 0, VM_FLAGS_ANYWHERE, SELF, a, false, &cur, &max, VM_INHERIT_SHARE), KERN_SUCCESS);
	((char *)twin)[0] = 'T'; CHECK_EQ(((char *)a)[0], 'T');
	mach_vm_deallocate(SELF, twin, vm_page_size);
	mach_port_t entry = 0;
	memory_object_size_t entrySize = vm_page_size;
	CHECK_EQ(mach_make_memory_entry_64(SELF, &entrySize, a, VM_PROT_READ | VM_PROT_WRITE, &entry, 0), KERN_SUCCESS);
	twin = 0;
	CHECK_EQ(mach_vm_map(SELF, &twin, vm_page_size, 0, VM_FLAGS_ANYWHERE, entry, 0, false, VM_PROT_READ | VM_PROT_WRITE, VM_PROT_READ | VM_PROT_WRITE, VM_INHERIT_NONE), KERN_SUCCESS);
	if (twin) { ((char *)a)[1] = 'U'; CHECK_EQ(((char *)twin)[1], 'U'); mach_vm_deallocate(SELF, twin, vm_page_size); }
	CHECK_EQ(mach_vm_deallocate(SELF, a, 3 * vm_page_size), KERN_SUCCESS);
	CHECK_EQ(mach_vm_read_overwrite(SELF, a, 1, (mach_vm_address_t)back, &got), KERN_INVALID_ADDRESS);
}

static kern_return_t map(mach_port_t entry, mach_vm_address_t *at, mach_vm_size_t size, mach_vm_offset_t mask, memory_object_offset_t offset, int copy, vm_prot_t prot)
{
	*at = 0;
	return mach_vm_map(SELF, at, size, mask, VM_FLAGS_ANYWHERE, entry, offset, copy, prot, prot, VM_INHERIT_SHARE);
}
static void memory_entries(void)
{
	const mach_vm_size_t page = vm_page_size;
	const vm_prot_t rw = VM_PROT_READ | VM_PROT_WRITE;
	mach_port_t whole = 0, part = 0, copied = 0, none = 0;
	memory_object_size_t size = 8 * page;
	CHECK_EQ(mach_make_memory_entry_64(SELF, &size, 0, MAP_MEM_NAMED_CREATE | rw, &whole, 0), KERN_SUCCESS); CHECK_EQ(size, 8 * page);
	mach_vm_address_t a, b, c;
	CHECK_EQ(map(whole, &a, 8 * page, 0, 0, 0, rw), KERN_SUCCESS); CHECK_EQ(((int *)a)[0], 0);
	/* any alignment, as allocators ask for */
	CHECK_EQ(map(whole, &b, 2 * page, (1 << 20) - 1, 3 * page, 0, rw), KERN_SUCCESS); CHECK_EQ(b % (1 << 20), 0);
	*(int *)(a + 3 * page) = 33; CHECK_EQ(*(int *)b, 33); *(int *)(b + page) = 44; CHECK_EQ(*(int *)(a + 4 * page), 44);
	/* an entry of part of another, with fewer rights */
	size = 2 * page;
	CHECK_EQ(mach_make_memory_entry_64(SELF, &size, 3 * page, VM_PROT_READ, &part, whole), KERN_SUCCESS); CHECK_EQ(size, 2 * page);
	CHECK_EQ(map(part, &c, page, 0, page, 0, rw), KERN_INVALID_RIGHT);
	CHECK_EQ(map(part, &c, 3 * page, 0, 0, 0, VM_PROT_READ), KERN_INVALID_ARGUMENT);
	CHECK_EQ(map(part, &c, page, 0, page, 0, VM_PROT_READ), KERN_SUCCESS); CHECK_EQ(*(int *)c, 44);
	mach_vm_deallocate(SELF, c, page);
	/* a private copy of it */
	CHECK_EQ(map(part, &c, page, 0, page, 1, rw), KERN_SUCCESS); *(int *)c = 55; CHECK_EQ(*(int *)(a + 4 * page), 44);
	mach_vm_deallocate(SELF, c, page);
	/* of memory that is already shared: no second copy comes to be */
	size = page;
	mach_port_t again = 0;
	CHECK_EQ(mach_make_memory_entry_64(SELF, &size, b, rw, &again, 0), KERN_SUCCESS);
	CHECK_EQ(map(again, &c, page, 0, 0, 0, rw), KERN_SUCCESS); *(int *)c = 66; CHECK_EQ(*(int *)(a + 3 * page), 66);
	mach_vm_deallocate(SELF, c, page);
	/* as it is now */
	size = page;
	CHECK_EQ(mach_make_memory_entry_64(SELF, &size, a + 3 * page, MAP_MEM_VM_COPY | rw, &copied, 0), KERN_SUCCESS);
	*(int *)(a + 3 * page) = 77;
	CHECK_EQ(map(copied, &c, page, 0, 0, 0, rw), KERN_SUCCESS); CHECK_EQ(*(int *)c, 66);
	mach_vm_deallocate(SELF, c, page);
	/* errors */
	size = page; CHECK_EQ(mach_make_memory_entry_64(SELF, &size, 16, rw, &none, 0), KERN_INVALID_ADDRESS); CHECK_EQ(none, 0);
	mach_vm_protect(SELF, a, page, false, VM_PROT_READ);
	size = page; CHECK_EQ(mach_make_memory_entry_64(SELF, &size, a, rw, &none, 0), KERN_PROTECTION_FAILURE);
	/* handed to another process, which outlives nothing of it */
	const mach_port_t p = receive_right();
	const pid_t child = fork();
	if (!child) { *(int *)(a + 7 * page) = 88; _exit(0); }
	int status = 1; waitpid(child, &status, 0); CHECK_EQ(status, 0); CHECK_EQ(*(int *)(a + 7 * page), 88);
	/* sharing memory over and over neither fails nor forgets it */
	int bad = 0;
	mach_vm_address_t m = 0;
	mach_vm_allocate(SELF, &m, page, VM_FLAGS_ANYWHERE); *(int *)m = 5;
	for (int i = 0; i < 2000; i++)
	{
		vm_prot_t cur, max;
		c = 0;
		if (mach_vm_remap(SELF, &c, page, 0, VM_FLAGS_ANYWHERE, SELF, m, false, &cur, &max, VM_INHERIT_SHARE)) { bad++; continue; }
		*(int *)c += 1; bad += *(int *)m != 6 + i; mach_vm_deallocate(SELF, c, page);
	}
	CHECK_EQ(bad, 0);
	mach_vm_deallocate(SELF, m, page); mach_vm_deallocate(SELF, a, 8 * page); mach_vm_deallocate(SELF, b, 2 * page);
	mach_port_destroy(SELF, p); mach_port_deallocate(SELF, whole); mach_port_deallocate(SELF, part); mach_port_deallocate(SELF, copied); mach_port_deallocate(SELF, again);
	/* what isn't implemented is refused, to the caller alone */
	int state = -1; m = 0;
	mach_vm_allocate(SELF, &m, page, VM_FLAGS_PURGABLE | VM_FLAGS_ANYWHERE);
	CHECK_EQ(mach_vm_purgable_control(SELF, m, VM_PURGABLE_GET_STATE, &state), KERN_SUCCESS); CHECK_EQ(state, VM_PURGABLE_NONVOLATILE);
	mach_vm_deallocate(SELF, m, page);
}

static mach_port_t exceptions;
static struct { exception_type_t type; mach_exception_data_type_t code[2]; thread_t thread; } caught;
#pragma pack(4)
typedef struct { mach_msg_header_t h; mach_msg_body_t b; mach_msg_port_descriptor_t thread, task; NDR_record_t ndr; exception_type_t type; mach_msg_type_number_t count; int64_t code[2]; char room[256]; } Raise;
typedef struct { mach_msg_header_t h; NDR_record_t ndr; kern_return_t result; } Raised;
#pragma pack()
static void *handler(void *page)
{
	Raise m;
	CHECK_EQ(mach_msg(&m.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof m, exceptions, 5000, 0), KERN_SUCCESS);
	caught.type = m.type; caught.code[0] = m.code[0]; caught.code[1] = m.code[1]; caught.thread = m.thread.name;
	CHECK_EQ(mach_vm_protect(SELF, (mach_vm_address_t)page, vm_page_size, false, VM_PROT_READ | VM_PROT_WRITE), KERN_SUCCESS);
	Raised r = { { MACH_MSGH_BITS(MACH_MSGH_BITS_REMOTE(m.h.msgh_bits), 0), sizeof r, m.h.msgh_remote_port, 0, 0, m.h.msgh_id + 100 }, m.ndr, KERN_SUCCESS };
	CHECK_EQ(mach_msg(&r.h, MACH_SEND_MSG, sizeof r, 0, 0, 0, 0), KERN_SUCCESS);
	return NULL;
}
static void exception_is_handled(void)
{
	mach_vm_address_t page = 0;
	mach_vm_allocate(SELF, &page, vm_page_size, VM_FLAGS_ANYWHERE);
	mach_vm_protect(SELF, page, vm_page_size, false, VM_PROT_NONE);
	exceptions = receive_right();
	mach_port_insert_right(SELF, exceptions, exceptions, MACH_MSG_TYPE_MAKE_SEND);
	CHECK_EQ(task_set_exception_ports(SELF, EXC_MASK_BAD_ACCESS, exceptions, EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES, THREAD_STATE_NONE), KERN_SUCCESS);
	pthread_t t;
	pthread_create(&t, NULL, handler, (void *)page);
	*(volatile int *)(page + 40) = 1234;	/* resumed once the handler has made the page writable */
	CHECK_EQ(*(volatile int *)(page + 40), 1234);
	pthread_join(t, NULL);
	CHECK_EQ(caught.type, EXC_BAD_ACCESS); CHECK_EQ(caught.code[0], KERN_PROTECTION_FAILURE); CHECK_EQ(caught.code[1], page + 40); CHECK_EQ(caught.thread, mach_thread_self());
	task_set_exception_ports(SELF, EXC_MASK_BAD_ACCESS, 0, EXCEPTION_DEFAULT, THREAD_STATE_NONE);
	mach_port_destroy(SELF, exceptions); mach_vm_deallocate(SELF, page, vm_page_size);
}

static void between_processes(void)
{
	/* The child finds our service by name, hands over a port, and dies holding a right of ours. */
	mach_port_t service = 0;
	char name[64];
	snprintf(name, sizeof name, "org.darlinghq.guest-mach.%d", getpid());
	CHECK_EQ(bootstrap_check_in(bootstrap_port, name, &service), KERN_SUCCESS);
	const pid_t child = fork();
	if (!child)
	{
		mach_port_t to = 0, mine = 0;
		if (bootstrap_look_up(bootstrap_port, name, &to)) _exit(1);
		mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &mine);
		Simple m = { { MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND), SENT, to, mine, 0, 1 }, 41 };
		if (mach_msg(&m.h, MACH_SEND_MSG, m.h.msgh_size, 0, 0, 0, 0)) _exit(2);
		if (receive(mine, &m, 5000)) _exit(3);
		_exit(m.value == 42 ? 7 : 4);
	}
	Simple m;
	int status = 0;
	CHECK_EQ(receive(service, &m, 5000), KERN_SUCCESS); CHECK_EQ(m.value, 41);
	const mach_port_t child_port = m.h.msgh_remote_port, notify = receive_right();
	mach_port_t old = 0;
	CHECK_EQ(mach_port_request_notification(SELF, child_port, MACH_NOTIFY_DEAD_NAME, 0, notify, MACH_MSG_TYPE_MAKE_SEND_ONCE, &old), KERN_SUCCESS);
	CHECK_EQ(send(child_port, MACH_MSG_TYPE_COPY_SEND, 0, 42, 1000), KERN_SUCCESS);
	CHECK_EQ(waitpid(child, &status, 0), child); CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 7, "%x", status);
	CHECK_EQ(receive(notify, &m, 5000), KERN_SUCCESS); CHECK_EQ(m.h.msgh_id, MACH_NOTIFY_DEAD_NAME);
	CHECK_EQ(send(child_port, MACH_MSG_TYPE_COPY_SEND, 0, 1, 0), MACH_SEND_INVALID_DEST);
	mach_port_t none = 0;
	CHECK_EQ(bootstrap_look_up(bootstrap_port, "org.darlinghq.never-registered", &none), BOOTSTRAP_UNKNOWN_SERVICE);
	mach_port_destroy(SELF, service); mach_port_destroy(SELF, notify);
}

static mach_msg_type_number_t port_count(void)
{
	mach_port_name_array_t names;
	mach_port_type_array_t types;
	mach_msg_type_number_t n = 0, m = 0;
	CHECK_EQ(mach_port_names(SELF, &names, &n, &types, &m), KERN_SUCCESS);
	vm_deallocate(SELF, (vm_address_t)names, n * sizeof *names); vm_deallocate(SELF, (vm_address_t)types, m * sizeof *types);
	return n;
}
static void nothing_leaks(void)
{
	mach_port_t p = receive_right();
	const mach_msg_type_number_t before = port_count();
	Simple m;
	int bad = 0;
	for (int i = 0; i < 10000; i++)
	{
		mach_port_t r;
		vm_address_t a;
		bad += !!mach_port_allocate(SELF, MACH_PORT_RIGHT_RECEIVE, &r);
		bad += !!send(p, MACH_MSG_TYPE_MAKE_SEND, r, i, 1000);
		bad += !!receive(p, &m, 1000) || m.value != i;
		bad += !!send(m.h.msgh_remote_port, MACH_MSG_TYPE_MOVE_SEND_ONCE, 0, i, 1000);
		bad += !!receive(r, &m, 1000) || m.value != i;
		bad += !!mach_port_mod_refs(SELF, r, MACH_PORT_RIGHT_RECEIVE, -1);
		bad += !!vm_allocate(SELF, &a, 65536, VM_FLAGS_ANYWHERE); *(char *)a = 1; bad += !!vm_deallocate(SELF, a, 65536);
	}
	CHECK_EQ(bad, 0); CHECK_EQ(port_count(), before);
	mach_port_destroy(SELF, p);
}

int main(void)
{
	CASE(rights); CASE(messages); CASE(port_sets); CASE(descriptors); CASE(notifications); CASE(memory); CASE(memory_entries); CASE(exception_is_handled); CASE(between_processes); CASE(nothing_leaks);
	return CHECK_DONE();
}
