#define COBJMACROS
#define UNICODE
#include <initguid.h>
#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { TEXT_CAPACITY = 1 << 18, PATH_CHARS = 32768 };

typedef struct Handover {
    bool is_active;
    char way;
    size_t length;
    char text[TEXT_CAPACITY];
} Handover;

static Handover handover;
static bool is_hovering;
static bool is_welcome;
static HWND host;

static FORMATETC file_list = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};

static bool take_files(HDROP files, char way) {
    static wchar_t path[PATH_CHARS];
    if (handover.is_active) return false;
    size_t length = 0;
    UINT count = DragQueryFileW(files, 0xffffffff, NULL, 0);
    for (UINT i = 0; i < count; i++) {
        if (!DragQueryFileW(files, i, path, PATH_CHARS)) continue;
        int wrote = WideCharToMultiByte(CP_UTF8, 0, path, -1, handover.text + length, (int)(TEXT_CAPACITY - length), NULL, NULL);
        if (!wrote) break;
        length += (size_t)wrote;
        handover.text[length - 1] = '\n';
    }
    if (!length) return false;
    handover.way = way;
    handover.length = length;
    handover.is_active = true;
    return true;
}

static HRESULT STDMETHODCALLTYPE query_interface(IDropTarget *self, REFIID kind, void **out) {
    bool is_known = IsEqualIID(kind, &IID_IUnknown) || IsEqualIID(kind, &IID_IDropTarget);
    *out = is_known ? self : NULL;
    return is_known ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE keep_alive(IDropTarget *self) {
    (void)self;
    return 1;
}

static DWORD answer_hover(DWORD allowed) { return is_hovering && is_welcome ? allowed & DROPEFFECT_COPY : DROPEFFECT_NONE; }

static HRESULT STDMETHODCALLTYPE on_enter(IDropTarget *self, IDataObject *data, DWORD keys, POINTL at, DWORD *effect) {
    (void)self;
    (void)keys;
    (void)at;
    is_hovering = IDataObject_QueryGetData(data, &file_list) == S_OK;
    *effect = answer_hover(*effect);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE on_over(IDropTarget *self, DWORD keys, POINTL at, DWORD *effect) {
    (void)self;
    (void)keys;
    (void)at;
    *effect = answer_hover(*effect);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE on_leave(IDropTarget *self) {
    (void)self;
    is_hovering = false;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE on_drop(IDropTarget *self, IDataObject *data, DWORD keys, POINTL at, DWORD *effect) {
    (void)self;
    (void)keys;
    (void)at;
    *effect = answer_hover(*effect);
    is_hovering = false;
    STGMEDIUM medium = {0};
    if (*effect == DROPEFFECT_NONE || IDataObject_GetData(data, &file_list, &medium) != S_OK) return S_OK;
    if (!take_files(medium.hGlobal, 'd')) *effect = DROPEFFECT_NONE;
    ReleaseStgMedium(&medium);
    return S_OK;
}

static IDropTargetVtbl drop_calls = {query_interface, keep_alive, keep_alive, on_enter, on_over, on_leave, on_drop};
static IDropTarget drop_target = {&drop_calls};

static BOOL CALLBACK find_own_window(HWND window, LPARAM found) {
    if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER)) return TRUE;
    *(HWND *)found = window;
    return FALSE;
}

void bloodetcher_files_welcome(uint32_t welcome) {
    is_welcome = welcome != 0;
    if (host) return;
    EnumThreadWindows(GetCurrentThreadId(), find_own_window, (LPARAM)&host);
    if (host && SUCCEEDED(OleInitialize(NULL))) RegisterDragDrop(host, &drop_target);
}

uint32_t bloodetcher_files_hovering(void) { return is_hovering && is_welcome; }

uint32_t bloodetcher_files_arriving(void) { return handover.is_active; }

uint32_t bloodetcher_files_paste(void) {
    if (handover.is_active) return 1;
    if (!IsClipboardFormatAvailable(CF_HDROP) || !OpenClipboard(host)) return 0;
    HANDLE files = GetClipboardData(CF_HDROP);
    bool is_taken = files && take_files(files, 'p');
    CloseClipboard();
    return is_taken;
}

int64_t bloodetcher_files_take(uint8_t *out, size_t capacity) {
    if (!handover.is_active) return -1;
    handover.is_active = false;
    if (handover.length + 2 > capacity) return 0;
    out[0] = (uint8_t)handover.way;
    out[1] = '\n';
    memcpy(out + 2, handover.text, handover.length);
    return (int64_t)(handover.length + 2);
}

int64_t bloodetcher_files_host_path(const uint8_t *path, size_t length, uint8_t *out, size_t capacity) {
    (void)path;
    (void)length;
    (void)out;
    (void)capacity;
    return -1;
}
