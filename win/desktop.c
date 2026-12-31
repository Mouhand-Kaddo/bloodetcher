#define COBJMACROS
#include "bloodetcher.h"
#include <knownfolders.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <string.h>

#define PATH_CHARS 32768

static BOOL WINAPI is_stop_key(DWORD event) {
    return event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT;
}

uint32_t bloodetcher_ignore_keys(void) {
    return SetConsoleCtrlHandler(is_stop_key, TRUE) ? 0 : GetLastError();
}

uint32_t bloodetcher_prepare(void) {
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) return GetLastError();
    if (!SetDllDirectoryW(L"")) return GetLastError();
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    DWORD outputs[2] = {STD_OUTPUT_HANDLE, STD_ERROR_HANDLE};
    for (int i = 0; i < 2; i++) {
        HANDLE screen = GetStdHandle(outputs[i]);
        DWORD mode = 0;
        if (GetConsoleMode(screen, &mode)) SetConsoleMode(screen, mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
    return 0;
}

static uint32_t give_text(const wchar_t *text, uint8_t *into, size_t room, uint32_t *len) {
    int wrote = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, (char *)into, (int)room, NULL, NULL);
    if (!wrote) return GetLastError();
    *len = (uint32_t)wrote - 1;
    return 0;
}

static HRESULT start_picker_at(IFileDialog *picker, const wchar_t *start, BOOL is_new) {
    static wchar_t folder[PATH_CHARS];
    if (!*start) return S_OK;
    wcscpy_s(folder, PATH_CHARS, start);
    if (is_new) {
        wchar_t *name = wcsrchr(folder, L'\\');
        if (FAILED(IFileDialog_SetFileName(picker, name ? name + 1 : folder))) return S_FALSE;
        if (!name) return S_OK;
        *name = 0;
    }
    IShellItem *place = NULL;
    if (FAILED(SHCreateItemFromParsingName(folder, NULL, &IID_IShellItem, (void **)&place))) return S_FALSE;
    IFileDialog_SetFolder(picker, place);
    IShellItem_Release(place);
    return S_OK;
}

static HRESULT show_picker(IFileDialog *picker, const wchar_t *start, BOOL is_new, wchar_t **picked) {
    static const COMDLG_FILTERSPEC images[] = {{L"Disk images", L"*.iso;*.img;*.raw;*.gz;*.xz;*.zst;*.bz2;*.zip"}, {L"All files", L"*.*"}};
    static const COMDLG_FILTERSPEC copies[] = {{L"Copies of drives", L"*.img;*.zst;*.vhd"}, {L"All files", L"*.*"}};
    FILEOPENDIALOGOPTIONS options = 0;
    IFileDialog_GetOptions(picker, &options);
    options = (options & ~FOS_OVERWRITEPROMPT) | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT | FOS_PATHMUSTEXIST | (is_new ? 0 : FOS_FILEMUSTEXIST);
    IFileDialog_SetOptions(picker, options);
    IFileDialog_SetTitle(picker, is_new ? L"Save the drive to a file" : L"Choose an image");
    IFileDialog_SetFileTypes(picker, 2, is_new ? copies : images);
    start_picker_at(picker, start, is_new);
    HRESULT status = IFileDialog_Show(picker, GetForegroundWindow());
    IShellItem *item = NULL;
    if (SUCCEEDED(status)) status = IFileDialog_GetResult(picker, &item);
    if (FAILED(status)) return status;
    status = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, picked);
    IShellItem_Release(item);
    return status;
}

uint32_t bloodetcher_pick_file(uint32_t is_new, const uint8_t *start, size_t start_len, uint8_t *into, size_t room, uint32_t *len) {
    static wchar_t wide_start[PATH_CHARS];
    *len = 0;
    if (start_len) MultiByteToWideChar(CP_UTF8, 0, (const char *)start, (int)start_len, wide_start, PATH_CHARS - 1);
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return ERROR_GEN_FAILURE;
    IFileDialog *picker = NULL;
    const CLSID *kind = is_new ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog;
    HRESULT status = CoCreateInstance(kind, NULL, CLSCTX_INPROC_SERVER, &IID_IFileDialog, (void **)&picker);
    if (FAILED(status)) return ERROR_GEN_FAILURE;
    wchar_t *picked = NULL;
    status = show_picker(picker, wide_start, is_new != 0, &picked);
    IFileDialog_Release(picker);
    if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return ERROR_CANCELLED;
    if (FAILED(status)) return ERROR_GEN_FAILURE;
    uint32_t answer = give_text(picked, into, room, len);
    CoTaskMemFree(picked);
    return answer;
}

static uint32_t append_text(const wchar_t *text, uint8_t *into, size_t room, uint32_t *len) {
    uint32_t added = 0;
    uint32_t status = give_text(text, into + *len, room - *len, &added);
    *len += added;
    return status;
}

uint32_t bloodetcher_region(uint8_t *into, size_t room, uint32_t *len) {
    wchar_t locale[LOCALE_NAME_MAX_LENGTH];
    DYNAMIC_TIME_ZONE_INFORMATION zone = {0};
    *len = 0;
    if (!GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH)) locale[0] = 0;
    locale[wcscspn(locale, L"_")] = 0;
    if (GetDynamicTimeZoneInformation(&zone) == TIME_ZONE_ID_INVALID) zone.TimeZoneKeyName[0] = 0;
    uint32_t status = append_text(locale, into, room, len);
    if (!status) status = append_text(L"\n", into, room, len);
    return status ? status : append_text(zone.TimeZoneKeyName, into, room, len);
}

uint32_t bloodetcher_downloads_folder(uint8_t *into, size_t room, uint32_t *len) {
    wchar_t *folder = NULL;
    *len = 0;
    uint32_t status = SHGetKnownFolderPath(&FOLDERID_Downloads, KF_FLAG_DONT_VERIFY, NULL, &folder) == S_OK ? give_text(folder, into, room, len) : ERROR_NOT_FOUND;
    CoTaskMemFree(folder);
    return status;
}

uint32_t bloodetcher_apps_use_light(uint32_t *value) {
    DWORD room = sizeof *value;
    return (uint32_t)RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, value, &room);
}

static BOOL is_key_queued(HANDLE keyboard) {
    INPUT_RECORD events[64];
    DWORD count = 0;
    if (!PeekConsoleInputW(keyboard, events, ARRAYSIZE(events), &count)) return TRUE;
    for (DWORD i = 0; i < count; i++) {
        if (events[i].EventType == KEY_EVENT && events[i].Event.KeyEvent.bKeyDown && events[i].Event.KeyEvent.uChar.UnicodeChar) return TRUE;
    }
    if (count) ReadConsoleInputW(keyboard, events, count, &count);
    return FALSE;
}

static BOOL is_input_ready(HANDLE input, DWORD kind) {
    if (kind == FILE_TYPE_CHAR) return is_key_queued(input);
    if (kind != FILE_TYPE_PIPE) return TRUE;
    DWORD waiting = 0;
    return !PeekNamedPipe(input, NULL, 0, NULL, &waiting, NULL) || waiting > 0;
}

uint32_t bloodetcher_input_ready(uint32_t wait_ms) {
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD kind = GetFileType(input);
    ULONGLONG deadline = GetTickCount64() + wait_ms;
    while (!is_input_ready(input, kind)) {
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) return 0;
        Sleep((DWORD)min(deadline - now, 10));
    }
    return 1;
}

static BOOL CALLBACK find_seen_window(HWND window, LPARAM found) {
    if (!IsWindowVisible(window) || IsIconic(window)) return TRUE;
    *(BOOL *)found = TRUE;
    return FALSE;
}

static uint64_t in_milliseconds(FILETIME time) {
    return (((uint64_t)time.dwHighDateTime << 32) | time.dwLowDateTime) / 10000;
}

uint32_t bloodetcher_amd_effort(uint64_t *at, uint64_t *spent) {
    if (!GetModuleHandleW(L"amdxc64.dll")) return ERROR_NOT_FOUND;
    BOOL is_seen = FALSE;
    EnumThreadWindows(GetCurrentThreadId(), find_seen_window, (LPARAM)&is_seen);
    if (!is_seen) return ERROR_NOT_READY;
    FILETIME born, gone, system, own;
    if (!GetProcessTimes(GetCurrentProcess(), &born, &gone, &system, &own)) return GetLastError();
    *at = GetTickCount64();
    *spent = in_milliseconds(system) + in_milliseconds(own);
    return 0;
}
