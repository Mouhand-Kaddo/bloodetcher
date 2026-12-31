#include "bloodetcher.h"
#include <stdlib.h>

#define SLOTS 128
#define HOLD_WAIT_MS 20000

enum { HOLD_RUNS, HOLD_ENDED, HOLD_UNWANTED };

typedef struct Hold {
    volatile LONG stage;
    uint32_t number;
    uint32_t status;
    uint32_t count;
    HANDLE held[MAX_VOLUMES];
} Hold;

typedef struct Slot {
    volatile LONG is_taken;
    HANDLE handle;
    BOOL is_disk;
    SRWLOCK first_write;
    volatile LONG is_written;
    uint32_t number;
    uint64_t arrival;
    uint32_t held_count;
    HANDLE held[MAX_VOLUMES];
} Slot;

static Slot slots[SLOTS];
static __thread HANDLE own_event;

static uint32_t take_slot(HANDLE handle, BOOL is_disk, uint32_t number, uint32_t *taken) {
    for (uint32_t i = 0; i < SLOTS; i++) {
        if (InterlockedCompareExchange(&slots[i].is_taken, 1, 0)) continue;
        slots[i].handle = handle;
        slots[i].is_disk = is_disk;
        slots[i].number = number;
        slots[i].held_count = 0;
        slots[i].is_written = 0;
        *taken = i;
        return 0;
    }
    CloseHandle(handle);
    return ERROR_TOO_MANY_OPEN_FILES;
}

static HANDLE event_of_thread(void) {
    if (!own_event) own_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    return own_event;
}

static uint32_t finish_transfer(HANDLE disk, BOOL is_started, OVERLAPPED *order, uint32_t *moved) {
    DWORD got = 0;
    if (!is_started && GetLastError() != ERROR_IO_PENDING) return GetLastError();
    if (!GetOverlappedResult(disk, order, &got, TRUE)) return GetLastError();
    *moved = got;
    return 0;
}

static uint32_t command_disk(HANDLE disk, DWORD command, void *answer, DWORD room) {
    OVERLAPPED order = {.hEvent = event_of_thread()};
    DWORD got = 0;
    if (!order.hEvent) return ERROR_INVALID_HANDLE;
    BOOL is_done = DeviceIoControl(disk, command, NULL, 0, answer, room, NULL, &order);
    if (!is_done && GetLastError() != ERROR_IO_PENDING) return GetLastError();
    return GetOverlappedResult(disk, &order, &got, TRUE) ? 0 : GetLastError();
}

uint32_t number_of_open_disk(uint32_t slot, uint32_t *number) {
    STORAGE_DEVICE_NUMBER found = {0};
    if (slot >= SLOTS || !slots[slot].is_disk) return ERROR_INVALID_HANDLE;
    uint32_t status = command_disk(slots[slot].handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, &found, sizeof found);
    *number = found.DeviceNumber;
    return status;
}

uint32_t bloodetcher_open_disk(uint32_t number, uint32_t is_read_only, uint32_t *slot, Facts *facts) {
    wchar_t path[40] = {0};
    swprintf_s(path, ARRAYSIZE(path), L"\\\\.\\PhysicalDrive%u", number);
    DWORD flags = FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH | FILE_FLAG_OVERLAPPED;
    HANDLE disk = CreateFileW(path, GENERIC_READ | (is_read_only ? 0 : GENERIC_WRITE), FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, flags, NULL);
    if (disk == INVALID_HANDLE_VALUE) return GetLastError();
    uint32_t status = bloodetcher_describe(number, facts);
    if (status) {
        CloseHandle(disk);
        return status;
    }
    status = take_slot(disk, TRUE, number, slot);
    if (!status) slots[*slot].arrival = facts->arrival;
    return status;
}

uint32_t bloodetcher_media(uint32_t slot, uint64_t *arrival, uint32_t *changes) {
    if (slot >= SLOTS || !slots[slot].is_disk) return ERROR_INVALID_HANDLE;
    DWORD count = 0;
    uint32_t status = command_disk(slots[slot].handle, IOCTL_STORAGE_CHECK_VERIFY2, &count, sizeof count);
    *arrival = slots[slot].arrival;
    *changes = count;
    return status;
}

static DWORD WINAPI hold_in_time(void *order) {
    Hold *hold = order;
    hold->status = hold_volumes_of(hold->number, hold->held, MAX_VOLUMES, &hold->count);
    if (InterlockedCompareExchange(&hold->stage, HOLD_ENDED, HOLD_RUNS) == HOLD_RUNS) return 0;
    for (uint32_t i = 0; i < hold->count; i++) CloseHandle(hold->held[i]);
    free(hold);
    return 0;
}

uint32_t bloodetcher_hold_volumes(uint32_t slot) {
    if (slot >= SLOTS || !slots[slot].is_disk) return ERROR_INVALID_HANDLE;
    Hold *hold = calloc(1, sizeof *hold);
    if (!hold) return ERROR_OUTOFMEMORY;
    hold->number = slots[slot].number;
    HANDLE thread = CreateThread(NULL, 0, hold_in_time, hold, 0, NULL);
    if (!thread) {
        uint32_t trouble = GetLastError();
        free(hold);
        return trouble;
    }
    WaitForSingleObject(thread, HOLD_WAIT_MS);
    CloseHandle(thread);
    if (InterlockedCompareExchange(&hold->stage, HOLD_UNWANTED, HOLD_RUNS) == HOLD_RUNS) return ERROR_TIMEOUT;
    for (uint32_t i = 0; i < hold->count; i++) slots[slot].held[i] = hold->held[i];
    slots[slot].held_count = hold->count;
    uint32_t status = hold->status;
    free(hold);
    return status;
}

uint32_t bloodetcher_pin(uint64_t file, uint32_t is_loose, uint32_t *slot) {
    HANDLE pinned = ReOpenFile((HANDLE)(uintptr_t)file, GENERIC_READ, FILE_SHARE_READ | (is_loose ? FILE_SHARE_DELETE : 0), 0);
    return pinned == INVALID_HANDLE_VALUE ? GetLastError() : take_slot(pinned, FALSE, 0, slot);
}

uint32_t bloodetcher_read(uint32_t slot, uint64_t at, uint8_t *into, size_t len, uint32_t *moved) {
    OVERLAPPED order = {.Offset = (DWORD)at, .OffsetHigh = (DWORD)(at >> 32), .hEvent = event_of_thread()};
    *moved = 0;
    if (slot >= SLOTS || !slots[slot].is_disk || !order.hEvent || len > MAXDWORD) return ERROR_INVALID_HANDLE;
    HANDLE disk = slots[slot].handle;
    return finish_transfer(disk, ReadFile(disk, into, (DWORD)len, NULL, &order), &order, moved);
}

static BOOL is_read_only_volume(HANDLE volume) {
    DWORD got = 0;
    return !DeviceIoControl(volume, IOCTL_DISK_IS_WRITABLE, NULL, 0, NULL, 0, &got, NULL) && GetLastError() == ERROR_WRITE_PROTECT;
}

static uint32_t drop_read_only_partitions(const Slot *own) {
    for (uint32_t i = 0; i < own->held_count; i++) {
        if (is_read_only_volume(own->held[i])) return command_disk(own->handle, IOCTL_DISK_DELETE_DRIVE_LAYOUT, NULL, 0);
    }
    return 0;
}

static uint32_t prepare_first_write(Slot *own) {
    if (InterlockedCompareExchange(&own->is_written, 0, 0)) return 0;
    AcquireSRWLockExclusive(&own->first_write);
    uint32_t status = own->is_written ? 0 : drop_read_only_partitions(own);
    if (!status) InterlockedExchange(&own->is_written, 1);
    ReleaseSRWLockExclusive(&own->first_write);
    return status;
}

uint32_t bloodetcher_write(uint32_t slot, uint64_t at, const uint8_t *bytes, size_t len, uint32_t *moved) {
    OVERLAPPED order = {.Offset = (DWORD)at, .OffsetHigh = (DWORD)(at >> 32), .hEvent = event_of_thread()};
    *moved = 0;
    if (slot >= SLOTS || !slots[slot].is_disk || !order.hEvent || len > MAXDWORD) return ERROR_INVALID_HANDLE;
    HANDLE disk = slots[slot].handle;
    uint32_t status = prepare_first_write(&slots[slot]);
    if (status) return status;
    return finish_transfer(disk, WriteFile(disk, bytes, (DWORD)len, NULL, &order), &order, moved);
}

uint32_t bloodetcher_flush(uint32_t slot) {
    if (slot >= SLOTS || !slots[slot].is_disk) return ERROR_INVALID_HANDLE;
    return FlushFileBuffers(slots[slot].handle) ? 0 : GetLastError();
}

uint32_t bloodetcher_close(uint32_t slot) {
    if (slot >= SLOTS || !slots[slot].is_taken) return ERROR_INVALID_HANDLE;
    Slot *own = &slots[slot];
    if (own->is_disk && (own->held_count || own->is_written)) command_disk(own->handle, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0);
    CloseHandle(own->handle);
    for (uint32_t i = 0; i < own->held_count; i++) CloseHandle(own->held[i]);
    own->handle = NULL;
    own->is_disk = FALSE;
    own->held_count = 0;
    InterlockedExchange(&own->is_taken, 0);
    return 0;
}
