// POSIX calls the shared runtime uses that devkitA64's newlib leaves out.
#include <switch.h>
#include <sys/iosupport.h>
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// What libnx's fs_dev.c keeps for each open file: the FS service's file comes
// first, and it is all a positional read needs.
typedef struct
{
    FsFile file;
} FsdevFileHead;

static FsFile* FsdevFile(int fd)
{
    __handle* handle = __get_handle(fd);
    if (!handle || !handle->fileStruct) return NULL;
    // Every fsdev mount (sdmc:, romfs-on-fs, ...) has the same read function.
    const devoptab_t* sdmc = GetDeviceOpTab("sdmc");
    const devoptab_t* device = devoptab_list[handle->device];
    if (!sdmc || !device || device->read_r != sdmc->read_r) return NULL;
    return &((FsdevFileHead*)handle->fileStruct)->file;
}

// The FS service takes the buffer as an IPC mapping, which some memory -- the
// guest's views of its own pages -- may not allow; those reads go through here.
static ssize_t BouncedRead(FsFile* file, char* out, size_t count, s64 offset)
{
    enum { kBounce = 1 << 20 };
    char* bounce = memalign(0x1000, kBounce);
    if (!bounce) { errno = ENOMEM; return -1; }
    size_t done = 0;
    while (done < count)
    {
        const size_t want = count - done < kBounce ? count - done : kBounce;
        u64 got = 0;
        if (R_FAILED(fsFileRead(file, offset + (s64)done, bounce, want, FsReadOption_None, &got)))
        {
            free(bounce);
            if (done) return (ssize_t)done;
            errno = EIO;
            return -1;
        }
        memcpy(out + done, bounce, got);
        done += got;
        if (got < want) break;
    }
    free(bounce);
    return (ssize_t)done;
}

static pthread_mutex_t g_seekLock = PTHREAD_MUTEX_INITIALIZER;

// At a position, leaving the descriptor's own alone: kernel/volume.cpp lets
// several threads read one descriptor at once.
ssize_t pread(int fd, void* buf, size_t count, off_t offset)
{
    if (offset < 0) { errno = EINVAL; return -1; }
    if (!count) return 0;
    FsFile* file = FsdevFile(fd);
    if (file)
    {
        u64 got = 0;
        if (R_SUCCEEDED(fsFileRead(file, (s64)offset, buf, count, FsReadOption_None, &got))) return (ssize_t)got;
        return BouncedRead(file, buf, count, (s64)offset);
    }
    // Another device's descriptor: one reader at a time around its offset.
    pthread_mutex_lock(&g_seekLock);
    ssize_t got = -1;
    const off_t was = lseek(fd, 0, SEEK_CUR);
    if (was >= 0 && lseek(fd, offset, SEEK_SET) >= 0)
    {
        got = read(fd, buf, count);
        lseek(fd, was, SEEK_SET);
    }
    pthread_mutex_unlock(&g_seekLock);
    return got;
}

// libnx's record behind a pthread_t (nx/source/runtime/newlib.c), which hands
// out none of its own.
struct __pthread_t
{
    Thread thr;
    void* rc;
};

void __libnx_free(void* p);
void horizon_StackFinished(void* stack);   // platform_switch.cpp: a pooled stack free again

// libnx leaves detaching out, so newlib's pthread_detach -- std::thread::detach
// with it -- fails with ENOSYS and the C++ runtime throws. A detached thread is
// kept here instead until it has finished, and then closed and freed: its stack
// with it. Each detach collects the ones that have finished since the last, and
// so does horizon_CollectThreads, which StartThread calls before it asks for a
// stack: otherwise one that has just ended still holds its own.
static Mutex g_detachedLock;
static struct __pthread_t** g_detached;
static size_t g_detachedCount;
static size_t g_detachedCapacity;

// With g_detachedLock held.
static void CollectFinished(void)
{
    size_t kept = 0;
    for (size_t i = 0; i < g_detachedCount; i++)
    {
        struct __pthread_t* t = g_detached[i];
        if (R_SUCCEEDED(svcWaitSynchronizationSingle(t->thr.handle, 0)))
        {
            // A stack platform::StartThread gave it goes back to its pool,
            // once threadClose has unmapped the thread's view of it.
            void* stack = t->thr.owns_stack_mem ? NULL : t->thr.stack_mem;
            threadClose(&t->thr);
            __libnx_free(t);
            if (stack) horizon_StackFinished(stack);
        }
        else g_detached[kept++] = t;
    }
    g_detachedCount = kept;
}

void horizon_CollectThreads(void)
{
    mutexLock(&g_detachedLock);
    CollectFinished();
    mutexUnlock(&g_detachedLock);
}

// How many detached threads are still kept: running, or ended and not collected.
size_t horizon_DetachedThreads(void)
{
    mutexLock(&g_detachedLock);
    const size_t count = g_detachedCount;
    mutexUnlock(&g_detachedLock);
    return count;
}

int __syscall_thread_detach(struct __pthread_t* thread)
{
    if (!thread || thread == (struct __pthread_t*)~(uintptr_t)0) return EINVAL;
    mutexLock(&g_detachedLock);
    CollectFinished();
    if (g_detachedCount == g_detachedCapacity)
    {
        const size_t capacity = g_detachedCapacity ? g_detachedCapacity * 2 : 32;
        struct __pthread_t** grown = realloc(g_detached, capacity * sizeof *grown);
        if (!grown)
        {
            mutexUnlock(&g_detachedLock);
            return ENOMEM;
        }
        g_detached = grown;
        g_detachedCapacity = capacity;
    }
    g_detached[g_detachedCount++] = thread;
    mutexUnlock(&g_detachedLock);
    return 0;
}
