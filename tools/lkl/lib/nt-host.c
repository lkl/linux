#include <windows.h>
#include <assert.h>
#include <unistd.h>
#undef s_addr
#include <lkl_host.h>
#include "iomem.h"
#include "jmp_buf.h"

struct lkl_mutex {
	int recursive;
	HANDLE handle;
};

struct lkl_sem {
	HANDLE sem;
};

struct lkl_tls_key {
	DWORD key;
};

static struct lkl_sem *sem_alloc(int count)
{
	struct lkl_sem *sem = malloc(sizeof(struct lkl_sem));

	sem->sem = CreateSemaphore(NULL, count, 100, NULL);
	return sem;
}

static void sem_up(struct lkl_sem *sem)
{
	ReleaseSemaphore(sem->sem, 1, NULL);
}

static void sem_down(struct lkl_sem *sem)
{
	WaitForSingleObject(sem->sem, INFINITE);
}

static void sem_free(struct lkl_sem *sem)
{
	CloseHandle(sem->sem);
	free(sem);
}

static struct lkl_mutex *mutex_alloc(int recursive)
{
	struct lkl_mutex *_mutex = malloc(sizeof(struct lkl_mutex));
	if (!_mutex)
		return NULL;

	if (recursive)
		_mutex->handle = CreateMutex(0, FALSE, 0);
	else
		_mutex->handle = CreateSemaphore(NULL, 1, 100, NULL);
	_mutex->recursive = recursive;
	return _mutex;
}

static void mutex_lock(struct lkl_mutex *mutex)
{
	WaitForSingleObject(mutex->handle, INFINITE);
}

static void mutex_unlock(struct lkl_mutex *_mutex)
{
	if (_mutex->recursive)
		ReleaseMutex(_mutex->handle);
	else
		ReleaseSemaphore(_mutex->handle, 1, NULL);
}

static void mutex_free(struct lkl_mutex *_mutex)
{
	CloseHandle(_mutex->handle);
	free(_mutex);
}

struct nt_thread {
	HANDLE handle;
	void (*fn)(void *arg);
	void *arg;
};

static _Thread_local struct nt_thread *self;

static DWORD WINAPI thread_start(void *arg)
{
	struct nt_thread *thread = arg;

	self = thread;
	thread->fn(thread->arg);
	return 0;
}

static lkl_thread_t thread_create(void (*fn)(void *), void *arg)
{
	struct nt_thread *thread = malloc(sizeof(*thread));

	if (!thread)
		return 0;
	thread->fn = fn;
	thread->arg = arg;
	thread->handle = CreateThread(NULL, 0, thread_start, thread,
				      CREATE_SUSPENDED, NULL);
	if (!thread->handle) {
		free(thread);
		return 0;
	}

	ResumeThread(thread->handle);
	return (lkl_thread_t)thread;
}

static void thread_detach(void)
{
	if (self) {
		CloseHandle(self->handle);
		free(self);
		self = NULL;
	}
}

static void thread_exit(void)
{
	ExitThread(0);
}

static int thread_join(lkl_thread_t tid)
{
	struct nt_thread *thread = (struct nt_thread *)tid;
	DWORD ret = WaitForSingleObject(thread->handle, INFINITE);

	CloseHandle(thread->handle);
	free(thread);
	return ret == WAIT_OBJECT_0 ? 0 : -1;
}

static lkl_thread_t thread_self(void)
{
	/* External host threads need an identity but are never joined. */
	return self ? (lkl_thread_t)self : (lkl_thread_t)&self;
}

static int thread_equal(lkl_thread_t a, lkl_thread_t b)
{
	return a == b;
}

static struct lkl_tls_key *tls_alloc(void (*destructor)(void *))
{
	struct lkl_tls_key *ret = malloc(sizeof(struct lkl_tls_key));

	ret->key = FlsAlloc((PFLS_CALLBACK_FUNCTION)destructor);
	if (ret->key == TLS_OUT_OF_INDEXES) {
		free(ret);
		return NULL;
	}
	return ret;
}

static void tls_free(struct lkl_tls_key *key)
{
	/* setting to NULL first to prevent the callback from being called */
	FlsSetValue(key->key, NULL);
	FlsFree(key->key);
	free(key);
}

static int tls_set(struct lkl_tls_key *key, void *data)
{
	return FlsSetValue(key->key, data) ? 0 : -1;
}

static void *tls_get(struct lkl_tls_key *key)
{
	return FlsGetValue(key->key);
}


static unsigned long long time_ns(void)
{
	LARGE_INTEGER freq, now;
	unsigned long long counts, f;

	QueryPerformanceFrequency(&freq);
	QueryPerformanceCounter(&now);
	counts = now.QuadPart;
	f = freq.QuadPart;

	return (counts / f) * 1000000000ULL +
	       (counts % f) * 1000000000ULL / f;
}

struct timer {
	PTP_TIMER timer;
	void (*callback)(void);
};

static void CALLBACK timer_callback(PTP_CALLBACK_INSTANCE instance, void *arg,
				    PTP_TIMER timer)
{
	struct timer *t = arg;

	t->callback();
}

static void *timer_alloc(void (*fn)(void))
{
	struct timer *t = malloc(sizeof(*t));

	if (!t)
		return NULL;

	t->callback = fn;
	t->timer = CreateThreadpoolTimer(timer_callback, t, NULL);
	if (!t->timer) {
		free(t);
		return NULL;
	}

	return t;
}

static int timer_set_oneshot(void *timer, lkl_ulong_t ns)
{
	struct timer *t = timer;
	LARGE_INTEGER due;
	FILETIME time;

	/* Negative times are relative, in units of 100 ns. */
	due.QuadPart = -((LONGLONG)(ns / 100) + !!(ns % 100));
	time.dwLowDateTime = due.LowPart;
	time.dwHighDateTime = due.HighPart;
	SetThreadpoolTimer(t->timer, &time, 0, 0);
	return 0;
}

static void timer_free(void *timer)
{
	struct timer *t = timer;

	SetThreadpoolTimer(t->timer, NULL, 0, 0);
	WaitForThreadpoolTimerCallbacks(t->timer, TRUE);
	CloseThreadpoolTimer(t->timer);
	free(t);
}

static void panic(void)
{
	int *x = NULL;

	*x = 1;
	assert(0);
}

static void print(const char *str, int len)
{
	write(1, str, len);
}

static void *mem_alloc(lkl_ulong_t size)
{
	return malloc(size);
}

static void *nt_memcpy(void *dest, const void *src, lkl_ulong_t n)
{
	return memcpy(dest, src, (size_t)n);
}

static void *nt_memset(void *s, int c, lkl_ulong_t n)
{
	return memset(s, c, (size_t)n);
}

static void *nt_memmove(void *dest, const void *src, lkl_ulong_t n)
{
	return memmove(dest, src, (size_t)n);
}

struct lkl_host_operations lkl_host_ops = {
	.panic = panic,
	.memcpy = nt_memcpy,
	.memset = nt_memset,
	.memmove = nt_memmove,
	.thread_create = thread_create,
	.thread_detach = thread_detach,
	.thread_exit = thread_exit,
	.thread_join = thread_join,
	.thread_self = thread_self,
	.thread_equal = thread_equal,
	.sem_alloc = sem_alloc,
	.sem_free = sem_free,
	.sem_up = sem_up,
	.sem_down = sem_down,
	.mutex_alloc = mutex_alloc,
	.mutex_free = mutex_free,
	.mutex_lock = mutex_lock,
	.mutex_unlock = mutex_unlock,
	.tls_alloc = tls_alloc,
	.tls_free = tls_free,
	.tls_set = tls_set,
	.tls_get = tls_get,
	.time = time_ns,
	.timer_alloc = timer_alloc,
	.timer_set_oneshot = timer_set_oneshot,
	.timer_free = timer_free,
	.print = print,
	.mem_alloc = mem_alloc,
	.mem_free = free,
	.ioremap = lkl_ioremap,
	.iomem_access = lkl_iomem_access,
	.virtio_devices = lkl_virtio_devs,
	.jmp_buf_set = jmp_buf_set,
	.jmp_buf_longjmp = jmp_buf_longjmp,
};

int handle_get_capacity(struct lkl_disk disk, unsigned long long *res)
{
	LARGE_INTEGER tmp;

	if (!GetFileSizeEx(disk.handle, &tmp))
		return -1;

	*res = tmp.QuadPart;
	return 0;
}

static int blk_request(struct lkl_disk disk, struct lkl_blk_req *req)
{
	unsigned long long offset = req->sector * 512;
	OVERLAPPED ov = { 0, };
	int err = 0, ret;

	switch (req->type) {
	case LKL_DEV_BLK_TYPE_READ:
	case LKL_DEV_BLK_TYPE_WRITE:
	{
		int i;

		for (i = 0; i < req->count; i++) {
			DWORD res;
			struct iovec *buf = &req->buf[i];

			ov.Offset = offset & 0xffffffff;
			ov.OffsetHigh = offset >> 32;

			if (req->type == LKL_DEV_BLK_TYPE_READ)
				ret = ReadFile(disk.handle, buf->iov_base,
					       buf->iov_len, &res, &ov);
			else
				ret = WriteFile(disk.handle, buf->iov_base,
						buf->iov_len, &res, &ov);
			if (!ret) {
				lkl_printf("%s: I/O error: %d\n", __func__,
					   GetLastError());
				err = -1;
				goto out;
			}

			if (res != buf->iov_len) {
				lkl_printf("%s: I/O error: short: %d %d\n",
					   res, buf->iov_len);
				err = -1;
				goto out;
			}

			offset += buf->iov_len;
		}
		break;
	}
	case LKL_DEV_BLK_TYPE_FLUSH:
	case LKL_DEV_BLK_TYPE_FLUSH_OUT:
		ret = FlushFileBuffers(disk.handle);
		if (!ret)
			err = 1;
		break;
	default:
		return LKL_DEV_BLK_STATUS_UNSUP;
	}

out:
	if (err < 0)
		return LKL_DEV_BLK_STATUS_IOERR;

	return LKL_DEV_BLK_STATUS_OK;
}

struct lkl_dev_blk_ops lkl_dev_blk_ops = {
	.get_capacity = handle_get_capacity,
	.request = blk_request,
};

/* Needed to resolve linker error on Win32. We don't really support
 * any network IO on Windows, anyway, so there's no loss here. */
int lkl_netdevs_remove(void)
{
	return 0;
}
