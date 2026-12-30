#include "bloodetcher.h"
#include <string.h>

#define VOLUME_WAIT_MS 30000
#define FORMAT_WAIT_MS 600000

static uint32_t find_volume_now(uint32_t slot, wchar_t *path) {
    uint32_t number = 0;
    uint32_t number_after = 0;
    uint32_t status = number_of_open_disk(slot, &number);
    if (!status) status = find_only_volume(number, path);
    if (!status) status = number_of_open_disk(slot, &number_after);
    return status ? status : number_after == number ? 0 : ERROR_NOT_FOUND;
}

static uint32_t find_volume_of(uint32_t slot, wchar_t *path) {
    ULONGLONG deadline = GetTickCount64() + VOLUME_WAIT_MS;
    uint32_t status = find_volume_now(slot, path);
    while (status == ERROR_NOT_FOUND && GetTickCount64() < deadline) {
        Sleep(200);
        status = find_volume_now(slot, path);
    }
    return status;
}

static uint32_t run_format(wchar_t *volume, const wchar_t *kind, uint32_t cluster) {
    wchar_t program[MAX_PATH] = {0};
    wchar_t command[MAX_PATH * 2] = {0};
    wchar_t size[24] = {0};
    if (!GetSystemDirectoryW(program, ARRAYSIZE(program)) || wcscat_s(program, ARRAYSIZE(program), L"\\format.com")) return ERROR_FILE_NOT_FOUND;
    if (cluster) swprintf_s(size, ARRAYSIZE(size), L" /A:%u", cluster);
    swprintf_s(command, ARRAYSIZE(command), L"\"%ls\" %ls /FS:%ls%ls /Q /X /Y", program, volume, kind, size);
    SECURITY_ATTRIBUTES shared = {.nLength = sizeof shared, .bInheritHandle = TRUE};
    HANDLE nothing = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &shared, OPEN_EXISTING, 0, NULL);
    if (nothing == INVALID_HANDLE_VALUE) return GetLastError();
    STARTUPINFOW start = {.cb = sizeof start, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = nothing, .hStdOutput = nothing, .hStdError = nothing};
    PROCESS_INFORMATION child = {0};
    BOOL is_started = CreateProcessW(program, command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &start, &child);
    uint32_t status = is_started ? 0 : GetLastError();
    CloseHandle(nothing);
    if (!is_started) return status;
    DWORD code = 1;
    if (WaitForSingleObject(child.hProcess, FORMAT_WAIT_MS) != WAIT_OBJECT_0) {
        TerminateProcess(child.hProcess, 1);
        status = ERROR_TIMEOUT;
    } else if (!GetExitCodeProcess(child.hProcess, &code) || code) {
        status = ERROR_GEN_FAILURE;
    }
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return status;
}

static BOOL take_text(const uint8_t *text, size_t len, wchar_t *wide, int room) {
    int got = len ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)text, (int)len, wide, room - 1) : 0;
    wide[got] = 0;
    return got || !len;
}

uint32_t bloodetcher_format_volume(uint32_t slot, uint32_t is_ntfs, uint32_t cluster, const uint8_t *label, size_t label_len, uint8_t *into, size_t room, uint32_t *len) {
    wchar_t volume[VOLUME_NAME_CHARS] = {0};
    wchar_t name[64] = {0};
    *len = 0;
    if (!take_text(label, label_len, name, ARRAYSIZE(name))) return ERROR_INVALID_NAME;
    uint32_t status = find_volume_of(slot, volume);
    if (!status) status = run_format(volume, is_ntfs ? L"NTFS" : L"UDF /R:2.01", cluster);
    if (status) return status;
    if (wcscat_s(volume, ARRAYSIZE(volume), L"\\")) return ERROR_INVALID_NAME;
    if (*name && !SetVolumeLabelW(volume, name)) return GetLastError();
    int wrote = WideCharToMultiByte(CP_UTF8, 0, volume, -1, (char *)into, (int)room, NULL, NULL);
    if (!wrote) return GetLastError();
    *len = (uint32_t)wrote - 1;
    return 0;
}

uint32_t bloodetcher_flush_volume(uint32_t slot) {
    wchar_t path[VOLUME_NAME_CHARS] = {0};
    uint32_t status = find_volume_now(slot, path);
    if (status) return status;
    HANDLE volume = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (volume == INVALID_HANDLE_VALUE) return GetLastError();
    status = FlushFileBuffers(volume) ? 0 : GetLastError();
    CloseHandle(volume);
    return status;
}
