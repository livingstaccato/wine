/*
 * Direct test of the patched UnlockFileEx logic.
 * Calls NtUnlockFile from ntdll + SetEvent with low-bit masking,
 * exactly matching our kernelbase patch.
 */
#include <windows.h>
#include <winternl.h>
#include <stdio.h>

typedef NTSTATUS (WINAPI *pNtUnlockFile)(HANDLE, PIO_STATUS_BLOCK,
                                          PLARGE_INTEGER, PLARGE_INTEGER, PULONG);

static int failures = 0;

#define ok(cond, fmt, ...) do { \
    if (!(cond)) { \
        printf("FAIL: " fmt, ##__VA_ARGS__); \
        failures++; \
    } else { \
        printf("  ok: " fmt, ##__VA_ARGS__); \
    } \
} while(0)

/*
 * This is our patched UnlockFileEx, copied verbatim from the patch.
 * It replaces Wine's stub with proper overlapped support.
 */
static BOOL patched_UnlockFileEx(pNtUnlockFile NtUnlockFile_fn,
                                  HANDLE file, DWORD reserved,
                                  DWORD count_low, DWORD count_high,
                                  LPOVERLAPPED overlapped)
{
    LARGE_INTEGER count, offset;
    NTSTATUS status;

    if (reserved)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    count.u.LowPart = count_low;
    count.u.HighPart = count_high;
    offset.u.LowPart = overlapped->Offset;
    offset.u.HighPart = overlapped->OffsetHigh;

    status = NtUnlockFile_fn(file, (PIO_STATUS_BLOCK)overlapped, &offset, &count, NULL);

    if (overlapped->hEvent)
        SetEvent((HANDLE)((ULONG_PTR)overlapped->hEvent & ~(ULONG_PTR)1));

    if (status)
    {
        SetLastError(RtlNtStatusToDosError(status));
        return FALSE;
    }
    return TRUE;
}

int main(void)
{
    HMODULE ntdll;
    pNtUnlockFile NtUnlockFile_fn;
    HANDLE file, event;
    OVERLAPPED overlapped;
    BOOL ret;
    DWORD wait, written;
    char temppath[MAX_PATH], tempfile[MAX_PATH];

    ntdll = GetModuleHandleA("ntdll.dll");
    NtUnlockFile_fn = (pNtUnlockFile)GetProcAddress(ntdll, "NtUnlockFile");
    ok(NtUnlockFile_fn != NULL, "NtUnlockFile not found in ntdll\n");
    if (!NtUnlockFile_fn) return 1;

    GetTempPathA(MAX_PATH, temppath);
    GetTempFileNameA(temppath, "ulk", 0, tempfile);

    file = CreateFileA(tempfile, GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       CREATE_ALWAYS, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "CreateFile failed, err=%lu\n", GetLastError());

    ret = WriteFile(file, "test data for locking", 21, &written, NULL);
    ok(ret, "WriteFile failed, err=%lu\n", GetLastError());

    event = CreateEventA(NULL, TRUE, FALSE, NULL);
    ok(event != NULL, "CreateEvent failed\n");

    /* Test 1: patched UnlockFileEx signals hEvent */
    printf("\n--- Test 1: patched UnlockFileEx signals hEvent ---\n");
    memset(&overlapped, 0, sizeof(overlapped));
    overlapped.hEvent = event;

    ret = LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK, 0, 100, 0, &overlapped);
    ok(ret, "LockFileEx failed, err=%lu\n", GetLastError());

    ResetEvent(event);
    ret = patched_UnlockFileEx(NtUnlockFile_fn, file, 0, 100, 0, &overlapped);
    ok(ret, "patched UnlockFileEx failed, err=%lu\n", GetLastError());

    wait = WaitForSingleObject(event, 0);
    ok(wait == WAIT_OBJECT_0, "event not signaled, got %lu (expected 0)\n", wait);

    /* Test 2: hEvent with low-bit set (IOCP skip flag) */
    printf("\n--- Test 2: hEvent with low-bit set ---\n");
    overlapped.hEvent = event;
    ret = LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK, 0, 100, 0, &overlapped);
    ok(ret, "LockFileEx failed, err=%lu\n", GetLastError());

    ResetEvent(event);
    overlapped.hEvent = (HANDLE)((ULONG_PTR)event | 1);
    ret = patched_UnlockFileEx(NtUnlockFile_fn, file, 0, 100, 0, &overlapped);
    ok(ret, "patched UnlockFileEx failed, err=%lu\n", GetLastError());

    wait = WaitForSingleObject(event, 0);
    ok(wait == WAIT_OBJECT_0, "event not signaled with low-bit, got %lu\n", wait);

    /* Test 3: NULL hEvent — no crash, still unlocks */
    printf("\n--- Test 3: NULL hEvent ---\n");
    overlapped.hEvent = event;
    ret = LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK, 0, 100, 0, &overlapped);
    ok(ret, "LockFileEx failed, err=%lu\n", GetLastError());

    overlapped.hEvent = NULL;
    ret = patched_UnlockFileEx(NtUnlockFile_fn, file, 0, 100, 0, &overlapped);
    ok(ret, "patched UnlockFileEx with NULL hEvent failed, err=%lu\n", GetLastError());

    /* Test 4: IO_STATUS_BLOCK (overlapped.Internal) is updated */
    printf("\n--- Test 4: overlapped.Internal updated ---\n");
    overlapped.hEvent = event;
    ret = LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK, 0, 100, 0, &overlapped);
    ok(ret, "LockFileEx failed, err=%lu\n", GetLastError());

    overlapped.Internal = 0xdeadbeef;
    ret = patched_UnlockFileEx(NtUnlockFile_fn, file, 0, 100, 0, &overlapped);
    ok(ret, "patched UnlockFileEx failed, err=%lu\n", GetLastError());
    ok(overlapped.Internal == 0, "Internal not STATUS_SUCCESS, got %lx\n",
       (unsigned long)overlapped.Internal);

    /* Test 5: reserved != 0 must fail */
    printf("\n--- Test 5: reserved parameter validation ---\n");
    overlapped.hEvent = event;
    ret = LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK, 0, 100, 0, &overlapped);
    ok(ret, "LockFileEx failed, err=%lu\n", GetLastError());

    ret = patched_UnlockFileEx(NtUnlockFile_fn, file, 1, 100, 0, &overlapped);
    ok(!ret, "patched UnlockFileEx with reserved=1 should fail\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    /* clean up the lock from test 5 (used real UnlockFileEx since patched failed) */
    overlapped.hEvent = NULL;
    UnlockFileEx(file, 0, 100, 0, &overlapped);

    CloseHandle(event);
    CloseHandle(file);
    DeleteFileA(tempfile);

    printf("\n=== %s: %d failures ===\n", failures ? "FAILED" : "PASSED", failures);
    return failures;
}
