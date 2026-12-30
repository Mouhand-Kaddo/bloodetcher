#include "bloodetcher.h"
#include <bcrypt.h>
#include <string.h>

#define PATH_CHARS 32768
#define NAME_TRIES 16

static uint32_t give_path(const wchar_t *path, uint8_t *into, size_t room, uint32_t *len) {
    const wchar_t *plain = wcsncmp(path, L"\\\\?\\UNC\\", 8) != 0 && wcsncmp(path, L"\\\\?\\", 4) == 0 ? path + 4 : path;
    int wrote = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, plain, -1, (char *)into, (int)room, NULL, NULL);
    if (!wrote) return GetLastError();
    *len = (uint32_t)wrote - 1;
    return 0;
}

static BOOL take_path(const uint8_t *path, size_t len, wchar_t *wide, size_t room) {
    BOOL has_drive = len > 2 && path[1] == ':' && (path[2] == '\\' || path[2] == '/');
    size_t used = has_drive ? 4 : 0;
    if (has_drive) wmemcpy(wide, L"\\\\?\\", 4);
    int got = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)path, (int)len, wide + used, (int)(room - used - 1));
    if (!got) return FALSE;
    wide[used + (size_t)got] = 0;
    for (wchar_t *at = wide; *at; at++) {
        if (*at == L'/') *at = L'\\';
    }
    return TRUE;
}

static BOOL add_random_name(wchar_t *folder, const wchar_t *lead) {
    uint64_t number = 0;
    if (BCryptGenRandom(NULL, (PUCHAR)&number, sizeof number, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return FALSE;
    size_t used = wcslen(folder);
    const wchar_t *slash = used && folder[used - 1] == L'\\' ? L"" : L"\\";
    return swprintf_s(folder + used, PATH_CHARS - used, L"%ls%ls%016llx", slash, lead, number) > 0;
}

static uint32_t create_named(const uint8_t *folder, size_t folder_len, const wchar_t *lead, DWORD access, DWORD flags, wchar_t *path, HANDLE *file) {
    for (int attempt = 0; attempt < NAME_TRIES; attempt++) {
        if (!take_path(folder, folder_len, path, PATH_CHARS) || !add_random_name(path, lead)) return ERROR_INVALID_NAME;
        *file = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_NEW, flags, NULL);
        if (*file != INVALID_HANDLE_VALUE) return 0;
        if (GetLastError() != ERROR_FILE_EXISTS) return GetLastError();
    }
    return ERROR_FILE_EXISTS;
}

uint32_t bloodetcher_new_file(const uint8_t *folder, size_t folder_len, uint8_t *into, size_t room, uint32_t *len) {
    static wchar_t path[PATH_CHARS];
    HANDLE file = INVALID_HANDLE_VALUE;
    uint32_t status = create_named(folder, folder_len, L".bloodetcher-", GENERIC_READ | GENERIC_WRITE, FILE_ATTRIBUTE_HIDDEN, path, &file);
    if (status) return status;
    CloseHandle(file);
    return give_path(path, into, room, len);
}

uint32_t bloodetcher_keep_file(const uint8_t *from, size_t from_len, const uint8_t *to, size_t to_len) {
    static wchar_t hidden[PATH_CHARS];
    static wchar_t wanted[PATH_CHARS];
    if (!take_path(from, from_len, hidden, PATH_CHARS) || !take_path(to, to_len, wanted, PATH_CHARS)) return ERROR_INVALID_NAME;
    if (!MoveFileExW(hidden, wanted, 0)) return GetLastError();
    return SetFileAttributesW(wanted, FILE_ATTRIBUTE_NORMAL) ? 0 : GetLastError();
}

uint32_t bloodetcher_remove_file(const uint8_t *path, size_t len) {
    static wchar_t wide[PATH_CHARS];
    if (!take_path(path, len, wide, PATH_CHARS)) return ERROR_INVALID_NAME;
    return DeleteFileW(wide) ? 0 : GetLastError();
}

uint32_t bloodetcher_free_space(const uint8_t *folder, size_t len, uint64_t *available, uint32_t *longest) {
    static wchar_t path[PATH_CHARS];
    wchar_t volume[MAX_PATH] = {0};
    wchar_t kind[16] = {0};
    ULARGE_INTEGER available_bytes = {0};
    if (!take_path(folder, len, path, PATH_CHARS)) return ERROR_INVALID_NAME;
    if (!GetDiskFreeSpaceExW(path, &available_bytes, NULL, NULL)) return GetLastError();
    *available = available_bytes.QuadPart;
    BOOL is_known = GetVolumePathNameW(path, volume, ARRAYSIZE(volume)) && GetVolumeInformationW(volume, NULL, 0, NULL, NULL, NULL, kind, ARRAYSIZE(kind));
    *longest = is_known && wcsncmp(kind, L"FAT", 3) == 0 ? 0xffffffff : 0;
    return 0;
}

static void remove_forgotten(const uint8_t *folder, size_t len) {
    static wchar_t pattern[PATH_CHARS];
    if (!take_path(folder, len, pattern, PATH_CHARS - 16)) return;
    size_t used = wcslen(pattern);
    wcscpy_s(pattern + used, PATH_CHARS - used, L"\\unpacked-*");
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW(pattern, &found);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        wcscpy_s(pattern + used + 1, PATH_CHARS - used - 1, found.cFileName);
        HANDLE left = CreateFileW(pattern, DELETE, 0, NULL, OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, NULL);
        if (left != INVALID_HANDLE_VALUE) CloseHandle(left);
    } while (FindNextFileW(search, &found));
    FindClose(search);
}

uint32_t bloodetcher_fleeting_file(const uint8_t *folder, size_t folder_len, uint8_t *into, size_t room, uint32_t *len) {
    static wchar_t path[PATH_CHARS];
    static HANDLE held;
    remove_forgotten(folder, folder_len);
    uint32_t status = bloodetcher_ignore_keys();
    if (status) return status;
    status = create_named(folder, folder_len, L"unpacked-", GENERIC_READ | DELETE, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, path, &held);
    return status ? status : give_path(path, into, room, len);
}
