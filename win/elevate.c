#include "bloodetcher.h"
#include <aclapi.h>
#include <bcrypt.h>
#include <objbase.h>
#include <sddl.h>
#include <shellapi.h>
#include <stdlib.h>

#define PIPES 3
#define PIPE_BYTES 65536
#define NAME_CHARS 128
#define PATH_CHARS 32768
#define EXIT_DISMISSED 126
#define EXIT_REFUSED 127
#define CONNECT_MS 30000

static const wchar_t *const pipe_ends[PIPES] = {L"in", L"out", L"err"};

typedef struct Relay {
    HANDLE from;
    HANDLE to;
    HANDLE cut_off;
} Relay;

static BOOL name_pipe(wchar_t *name, const wchar_t *secret, int which) {
    return swprintf_s(name, NAME_CHARS, L"\\\\.\\pipe\\bloodetcher-%s-%s", secret, pipe_ends[which]) > 0;
}

static BOOL make_secret(wchar_t *secret, size_t chars) {
    uint8_t random[32] = {0};
    if (chars < 2 * sizeof random + 1) return FALSE;
    if (BCryptGenRandom(NULL, random, sizeof random, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return FALSE;
    for (size_t i = 0; i < sizeof random; i++) swprintf_s(secret + 2 * i, 3, L"%02x", random[i]);
    return TRUE;
}

static void *read_token(HANDLE token, TOKEN_INFORMATION_CLASS what) {
    DWORD bytes = 0;
    GetTokenInformation(token, what, NULL, 0, &bytes);
    void *answer = bytes ? calloc(1, bytes) : NULL;
    if (answer && !GetTokenInformation(token, what, answer, bytes, &bytes)) {
        free(answer);
        return NULL;
    }
    return answer;
}

uint32_t bloodetcher_is_elevated(void) {
    HANDLE token = NULL;
    TOKEN_ELEVATION elevation = {0};
    DWORD bytes = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 0;
    BOOL is_known = GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &bytes);
    CloseHandle(token);
    return is_known && elevation.TokenIsElevated ? 1 : 0;
}

static BOOL needs_other_admin(HANDLE token) {
    TOKEN_ELEVATION_TYPE *split = read_token(token, TokenElevationType);
    BOOL has_no_own_rights = split && *split == TokenElevationTypeDefault;
    free(split);
    return has_no_own_rights;
}

static BOOL let_administrators(HANDLE object, DWORD rights) {
    SID_IDENTIFIER_AUTHORITY windows = SECURITY_NT_AUTHORITY;
    PSID administrators = NULL;
    PSECURITY_DESCRIPTOR before = NULL;
    PACL old = NULL;
    PACL wider = NULL;
    BOOL is_done = FALSE;
    if (!AllocateAndInitializeSid(&windows, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &administrators)) return FALSE;
    EXPLICIT_ACCESSW rule = {.grfAccessPermissions = rights, .grfAccessMode = GRANT_ACCESS, .grfInheritance = NO_INHERITANCE};
    BuildTrusteeWithSidW(&rule.Trustee, administrators);
    if (!GetSecurityInfo(object, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &old, NULL, &before) && !SetEntriesInAclW(1, &rule, old, &wider)) {
        is_done = !SetSecurityInfo(object, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, wider, NULL);
    }
    LocalFree(wider);
    LocalFree(before);
    FreeSid(administrators);
    return is_done;
}

static BOOL let_administrators_know_us(void) {
    HANDLE token = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), READ_CONTROL | WRITE_DAC, &token)) return FALSE;
    BOOL is_done = let_administrators(token, TOKEN_QUERY | TOKEN_DUPLICATE) && let_administrators(GetCurrentProcess(), PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE);
    CloseHandle(token);
    return is_done;
}

static PSECURITY_DESCRIPTOR only_this_user(void) {
    HANDLE token = NULL;
    PSECURITY_DESCRIPTOR guard = NULL;
    wchar_t *sid = NULL;
    wchar_t rule[512] = {0};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return NULL;
    TOKEN_USER *user = read_token(token, TokenUser);
    BOOL is_other_admin = needs_other_admin(token);
    const wchar_t *shape = is_other_admin ? L"D:P(A;;GA;;;%s)(A;;GA;;;BA)" : L"D:P(A;;GA;;;%s)";
    BOOL is_ready = !is_other_admin || let_administrators_know_us();
    if (user && is_ready && ConvertSidToStringSidW(user->User.Sid, &sid) && swprintf_s(rule, ARRAYSIZE(rule), shape, sid) > 0) {
        ConvertStringSecurityDescriptorToSecurityDescriptorW(rule, SDDL_REVISION_1, &guard, NULL);
    }
    LocalFree(sid);
    free(user);
    CloseHandle(token);
    return guard;
}

static BOOL make_pipes(const wchar_t *secret, HANDLE *pipes) {
    PSECURITY_DESCRIPTOR guard = only_this_user();
    if (!guard) return FALSE;
    SECURITY_ATTRIBUTES rules = {.nLength = sizeof rules, .lpSecurityDescriptor = guard};
    BOOL is_ready = TRUE;
    for (int i = 0; i < PIPES; i++) {
        wchar_t name[NAME_CHARS] = {0};
        DWORD way = i == 0 ? PIPE_ACCESS_OUTBOUND : PIPE_ACCESS_INBOUND;
        DWORD mode = PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;
        if (name_pipe(name, secret, i)) {
            pipes[i] = CreateNamedPipeW(name, way | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED, mode, 1, PIPE_BYTES, PIPE_BYTES, 0, &rules);
        }
        if (pipes[i] == INVALID_HANDLE_VALUE) is_ready = FALSE;
    }
    LocalFree(guard);
    return is_ready;
}

static BOOL greet_client(HANDLE pipe, HANDLE client, DWORD client_id) {
    OVERLAPPED order = {.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL)};
    if (!order.hEvent) return FALSE;
    BOOL is_connected = ConnectNamedPipe(pipe, &order);
    DWORD status = is_connected ? 0 : GetLastError();
    if (status == ERROR_PIPE_CONNECTED) is_connected = TRUE;
    if (status == ERROR_IO_PENDING) {
        HANDLE waits[2] = {order.hEvent, client};
        DWORD got = 0;
        if (WaitForMultipleObjects(2, waits, FALSE, CONNECT_MS) != WAIT_OBJECT_0) CancelIoEx(pipe, &order);
        is_connected = GetOverlappedResult(pipe, &order, &got, TRUE);
    }
    CloseHandle(order.hEvent);
    ULONG caller = 0;
    return is_connected && GetNamedPipeClientProcessId(pipe, &caller) && caller == client_id;
}

static BOOL move_bytes(HANDLE pipe, BOOL is_read, void *bytes, DWORD len, HANDLE event, DWORD *moved) {
    OVERLAPPED order = {.hEvent = event};
    ResetEvent(event);
    BOOL is_done = is_read ? ReadFile(pipe, bytes, len, NULL, &order) : WriteFile(pipe, bytes, len, NULL, &order);
    if (!is_done && GetLastError() != ERROR_IO_PENDING) return FALSE;
    return GetOverlappedResult(pipe, &order, moved, TRUE);
}

static BOOL write_plain(HANDLE to, const uint8_t *bytes, DWORD len) {
    DWORD done = 0;
    while (done < len) {
        DWORD wrote = 0;
        if (!WriteFile(to, bytes + done, len - done, &wrote, NULL) || !wrote) return FALSE;
        done += wrote;
    }
    return TRUE;
}

static DWORD WINAPI relay_orders(void *given) {
    Relay *relay = given;
    HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
    uint8_t bytes[4096];
    DWORD got = 0;
    BOOL is_open = event != NULL;
    while (is_open && ReadFile(relay->from, bytes, sizeof bytes, &got, NULL) && got) {
        DWORD sent = 0;
        while (is_open && sent < got) {
            DWORD wrote = 0;
            is_open = move_bytes(relay->to, FALSE, bytes + sent, got - sent, event, &wrote) && wrote;
            sent += wrote;
        }
    }
    if (is_open) FlushFileBuffers(relay->to);
    CloseHandle(relay->to);
    return 0;
}

static DWORD WINAPI relay_answers(void *given) {
    Relay *relay = given;
    HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
    uint8_t bytes[4096];
    DWORD got = 0;
    while (event && move_bytes(relay->from, TRUE, bytes, sizeof bytes, event, &got) && got) {
        if (!write_plain(relay->to, bytes, got)) {
            SetEvent(relay->cut_off);
            break;
        }
    }
    CloseHandle(relay->from);
    return 0;
}

static uint32_t attend(HANDLE *pipes, HANDLE client) {
    static Relay relays[PIPES];
    HANDLE cut_off = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE threads[PIPES] = {0};
    relays[0] = (Relay){GetStdHandle(STD_INPUT_HANDLE), pipes[0], cut_off};
    relays[1] = (Relay){pipes[1], GetStdHandle(STD_OUTPUT_HANDLE), cut_off};
    relays[2] = (Relay){pipes[2], GetStdHandle(STD_ERROR_HANDLE), cut_off};
    for (int i = 0; i < PIPES; i++) {
        threads[i] = CreateThread(NULL, 0, i == 0 ? relay_orders : relay_answers, &relays[i], 0, NULL);
        if (!threads[i] || !cut_off) return EXIT_REFUSED;
    }
    HANDLE waits[2] = {cut_off, client};
    if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) == WAIT_OBJECT_0) return 1;
    WaitForMultipleObjects(2, threads + 1, TRUE, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(client, &code);
    return code;
}

static BOOL find_window_program(wchar_t *path, DWORD chars) {
    DWORD length = GetModuleFileNameW(NULL, path, chars);
    if (!length || length >= chars) return FALSE;
    wchar_t *dot = wcsrchr(path, L'.');
    if (dot && _wcsicmp(dot, L".com") == 0) {
        wcscpy_s(dot, 5, L".exe");
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) wcscpy_s(dot, 5, L".com");
    }
    return TRUE;
}

uint32_t bloodetcher_elevate(void) {
    static wchar_t program[PATH_CHARS];
    wchar_t secret[80] = {0};
    wchar_t words[160] = {0};
    HANDLE pipes[PIPES] = {INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE};
    bloodetcher_ignore_keys();
    if (!find_window_program(program, PATH_CHARS) || !make_secret(secret, ARRAYSIZE(secret)) || !make_pipes(secret, pipes)) return EXIT_REFUSED;
    if (swprintf_s(words, ARRAYSIZE(words), L"--serve %s %lu", secret, GetCurrentProcessId()) <= 0) return EXIT_REFUSED;
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return EXIT_REFUSED;
    SHELLEXECUTEINFOW start = {
        .cbSize = sizeof start,
        .fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI | SEE_MASK_UNICODE,
        .hwnd = GetForegroundWindow(),
        .lpVerb = L"runas",
        .lpFile = program,
        .lpParameters = words,
        .nShow = SW_HIDE,
    };
    if (!ShellExecuteExW(&start) || !start.hProcess) return GetLastError() == ERROR_CANCELLED ? EXIT_DISMISSED : EXIT_REFUSED;
    DWORD client = GetProcessId(start.hProcess);
    for (int i = 0; i < PIPES; i++) {
        if (!client || !greet_client(pipes[i], start.hProcess, client)) return EXIT_REFUSED;
    }
    return attend(pipes, start.hProcess);
}

static BOOL lies_beside_us(HANDLE process) {
    static wchar_t theirs[PATH_CHARS];
    static wchar_t ours[PATH_CHARS];
    DWORD their_chars = PATH_CHARS;
    DWORD our_chars = PATH_CHARS;
    if (!QueryFullProcessImageNameW(process, 0, theirs, &their_chars)) return FALSE;
    if (!QueryFullProcessImageNameW(GetCurrentProcess(), 0, ours, &our_chars)) return FALSE;
    wchar_t *their_end = wcsrchr(theirs, L'\\');
    wchar_t *our_end = wcsrchr(ours, L'\\');
    if (!their_end || !our_end) return FALSE;
    *their_end = 0;
    *our_end = 0;
    return CompareStringOrdinal(theirs, -1, ours, -1, TRUE) == CSTR_EQUAL;
}

static HANDLE join_pipe(const wchar_t *secret, int which, DWORD server) {
    wchar_t name[NAME_CHARS] = {0};
    SECURITY_ATTRIBUTES inherited = {.nLength = sizeof inherited, .bInheritHandle = TRUE};
    if (!name_pipe(name, secret, which)) return INVALID_HANDLE_VALUE;
    DWORD access = which == 0 ? GENERIC_READ : GENERIC_WRITE;
    HANDLE pipe = CreateFileW(name, access, 0, &inherited, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, NULL);
    if (pipe == INVALID_HANDLE_VALUE) return pipe;
    ULONG owner = 0;
    if (GetNamedPipeServerProcessId(pipe, &owner) && owner == server) return pipe;
    CloseHandle(pipe);
    return INVALID_HANDLE_VALUE;
}

static BOOL is_secret(const wchar_t *text) {
    return wcslen(text) == 64 && wcsspn(text, L"0123456789abcdef") == 64;
}

static HANDLE start_writer(HANDLE *pipes, DWORD server) {
    static wchar_t program[PATH_CHARS];
    static wchar_t words[PATH_CHARS + 16];
    wchar_t folder[MAX_PATH] = {0};
    wchar_t number[16] = {0};
    if (!GetModuleFileNameW(NULL, program, PATH_CHARS) || !GetSystemDirectoryW(folder, ARRAYSIZE(folder))) return NULL;
    if (swprintf_s(words, ARRAYSIZE(words), L"\"%s\" --writer", program) <= 0) return NULL;
    swprintf_s(number, ARRAYSIZE(number), L"%lu", server);
    if (!SetEnvironmentVariableW(L"BLOODETCHER_CALLER", number)) return NULL;
    SIZE_T room = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &room);
    LPPROC_THREAD_ATTRIBUTE_LIST shared = calloc(1, room);
    if (!shared || !InitializeProcThreadAttributeList(shared, 1, 0, &room)) return NULL;
    if (!UpdateProcThreadAttribute(shared, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pipes, PIPES * sizeof *pipes, NULL, NULL)) return NULL;
    STARTUPINFOEXW look = {
        .StartupInfo = {.cb = sizeof look, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = pipes[0], .hStdOutput = pipes[1], .hStdError = pipes[2]},
        .lpAttributeList = shared,
    };
    PROCESS_INFORMATION started = {0};
    BOOL is_started = CreateProcessW(program, words, NULL, NULL, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, NULL, folder, &look.StartupInfo, &started);
    DeleteProcThreadAttributeList(shared);
    free(shared);
    if (!is_started) return NULL;
    CloseHandle(started.hThread);
    return started.hProcess;
}

uint32_t bloodetcher_serve(const uint8_t *secret_text, size_t secret_bytes, uint32_t server) {
    wchar_t secret[80] = {0};
    HANDLE pipes[PIPES] = {INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE};
    if (secret_bytes != 64) return EXIT_REFUSED;
    for (size_t i = 0; i < secret_bytes; i++) secret[i] = secret_text[i];
    if (!is_secret(secret)) return EXIT_REFUSED;
    if (!bloodetcher_is_elevated()) return EXIT_REFUSED;
    HANDLE caller = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, server);
    if (!caller || !lies_beside_us(caller)) return EXIT_REFUSED;
    for (int i = 0; i < PIPES; i++) {
        pipes[i] = join_pipe(secret, i, server);
        if (pipes[i] == INVALID_HANDLE_VALUE) return EXIT_REFUSED;
    }
    HANDLE writer = start_writer(pipes, server);
    for (int i = 0; i < PIPES; i++) CloseHandle(pipes[i]);
    if (!writer) return EXIT_REFUSED;
    DWORD code = 1;
    WaitForSingleObject(writer, INFINITE);
    GetExitCodeProcess(writer, &code);
    return code;
}

uint32_t bloodetcher_act_as(uint32_t process) {
    HANDLE caller = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
    HANDLE token = NULL;
    HANDLE copy = NULL;
    if (!caller) return GetLastError();
    uint32_t status = 0;
    if (!OpenProcessToken(caller, TOKEN_QUERY | TOKEN_DUPLICATE, &token)) status = GetLastError();
    if (!status && !DuplicateTokenEx(token, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL, SecurityImpersonation, TokenImpersonation, &copy)) status = GetLastError();
    if (!status && !SetThreadToken(NULL, copy)) status = GetLastError();
    if (copy) CloseHandle(copy);
    if (token) CloseHandle(token);
    CloseHandle(caller);
    return status;
}
