#include <windows.h>
#include <stdio.h>

static int failures = 0;

#define ok(cond, fmt, ...) do { \
    if (!(cond)) { \
        printf("FAIL: " fmt, ##__VA_ARGS__); \
        failures++; \
    } else { \
        printf("ok: " fmt, ##__VA_ARGS__); \
    } \
} while(0)

int main(void)
{
    HANDLE file, event;
    OVERLAPPED overlapped;
    BOOL ret;
    DWORD wait, written;
    char temppath[MAX_PATH], tempfile[MAX_PATH];

    GetTempPathA(MAX_PATH, temppath);
    GetTempFileNameA(temppath, "ulk", 0, tempfile);

    file = CreateFileA(tempfile, GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       CREATE_ALWAYS, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "CreateFile failed, err=%lu\n", GetLastError());

    ret = WriteFile(file, "test data for locking", 21, &written, NULL);
    ok(ret, "WriteFile failed, err=%lu\n", GetLastError());

    event = CreateEventA(NULL, TRUE, FALSE, NULL);
    ok(event != NULL, "CreateEvent failed, err=%lu\n", GetLastError());

    /* Test 1: UnlockFileEx signals hEvent */
    printf("\n--- Test 1: UnlockFileEx with hEvent ---\n");
    memset(&overlapped, 0, sizeof(overlapped));
    overlapped.Offset = 0;
    overlapped.OffsetHigh = 0;
    overlapped.hEvent = event;

    ret = LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK, 0, 100, 0, &overlapped);
    ok(ret, "LockFileEx 0,100 failed, err=%lu\n", GetLastError());

    ResetEvent(event);
    ret = UnlockFileEx(file, 0, 100, 0, &overlapped);
    ok(ret, "UnlockFileEx 0,100 failed, err=%lu\n", GetLastError());

    wait = WaitForSingleObject(event, 0);
    ok(wait == WAIT_OBJECT_0, "event not signaled after UnlockFileEx, got %lu\n", wait);

    /* Test 2: UnlockFileEx with low-bit set on hEvent (IOCP skip flag) */
    printf("\n--- Test 2: UnlockFileEx with hEvent low-bit set ---\n");
    overlapped.hEvent = event;  /* restore clean handle */
    ret = LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK, 0, 100, 0, &overlapped);
    ok(ret, "LockFileEx 0,100 failed, err=%lu\n", GetLastError());

    ResetEvent(event);
    overlapped.hEvent = (HANDLE)((ULONG_PTR)event | 1);
    ret = UnlockFileEx(file, 0, 100, 0, &overlapped);
    ok(ret, "UnlockFileEx 0,100 failed, err=%lu\n", GetLastError());

    wait = WaitForSingleObject(event, 0);
    ok(wait == WAIT_OBJECT_0, "event not signaled with low-bit hEvent, got %lu\n", wait);

    /* Test 3: UnlockFileEx with NULL hEvent still works (no crash) */
    printf("\n--- Test 3: UnlockFileEx with NULL hEvent ---\n");
    overlapped.hEvent = event;
    ret = LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK, 0, 100, 0, &overlapped);
    ok(ret, "LockFileEx 0,100 failed, err=%lu\n", GetLastError());

    overlapped.hEvent = NULL;
    ret = UnlockFileEx(file, 0, 100, 0, &overlapped);
    ok(ret, "UnlockFileEx 0,100 with NULL hEvent failed, err=%lu\n", GetLastError());

    /* Test 4: IO_STATUS_BLOCK (overlapped Internal) is set */
    printf("\n--- Test 4: overlapped.Internal set after UnlockFileEx ---\n");
    overlapped.hEvent = event;
    ret = LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK, 0, 100, 0, &overlapped);
    ok(ret, "LockFileEx 0,100 failed, err=%lu\n", GetLastError());

    overlapped.Internal = 0xdeadbeef;
    ResetEvent(event);
    ret = UnlockFileEx(file, 0, 100, 0, &overlapped);
    ok(ret, "UnlockFileEx 0,100 failed, err=%lu\n", GetLastError());
    ok(overlapped.Internal == 0, "Internal not set to STATUS_SUCCESS, got %lx\n",
       (unsigned long)overlapped.Internal);

    CloseHandle(event);
    CloseHandle(file);
    DeleteFileA(tempfile);

    printf("\n=== %s: %d failures ===\n", failures ? "FAILED" : "PASSED", failures);
    return failures;
}
