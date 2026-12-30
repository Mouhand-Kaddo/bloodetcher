#include "bloodetcher.h"
#include <initguid.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <knownfolders.h>
#include <shlobj.h>
#include <stdlib.h>
#include <string.h>

static const GUID disk_interface = {0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}};
static const GUID ldm_metadata = {0x5808c8aa, 0x7e8f, 0x42e0, {0x85, 0xd2, 0xe1, 0xe9, 0x04, 0x34, 0xcf, 0xb3}};
static const GUID ldm_data = {0xaf9b60a0, 0x1431, 0x4f62, {0xbc, 0x68, 0x33, 0x11, 0x71, 0x4a, 0x69, 0xad}};
static const GUID storage_pool = {0xe75caf8f, 0xf680, 0x4cee, {0xaf, 0xa3, 0xb0, 0x01, 0xe5, 0x6e, 0xfc, 0x2d}};

typedef struct Extents {
    DWORD count;
    DISK_EXTENT items[MAX_EXTENTS];
} Extents;

typedef struct SystemDisks {
    uint32_t numbers[MAX_EXTENTS * 8];
    uint32_t count;
    BOOL has_windows;
} SystemDisks;

static HANDLE open_quietly(const wchar_t *path) {
    return CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

uint32_t disk_number_of(HANDLE device, uint32_t *number) {
    STORAGE_DEVICE_NUMBER found = {0};
    DWORD got = 0;
    if (!DeviceIoControl(device, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &found, sizeof found, &got, NULL)) return GetLastError();
    if (found.DeviceType != FILE_DEVICE_DISK) return ERROR_NOT_FOUND;
    *number = found.DeviceNumber;
    return 0;
}

static wchar_t *disk_interfaces(void) {
    for (int attempt = 0; attempt < 8; attempt++) {
        ULONG chars = 0;
        if (CM_Get_Device_Interface_List_SizeW(&chars, (GUID *)&disk_interface, NULL, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) return NULL;
        wchar_t *list = calloc((size_t)chars + 1, sizeof *list);
        if (!list) return NULL;
        CONFIGRET answer = CM_Get_Device_Interface_ListW((GUID *)&disk_interface, NULL, list, chars, CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
        if (answer == CR_SUCCESS) return list;
        free(list);
        if (answer != CR_BUFFER_SMALL) return NULL;
    }
    return NULL;
}

static uint32_t number_of_interface(const wchar_t *path, uint32_t *number) {
    HANDLE device = open_quietly(path);
    if (device == INVALID_HANDLE_VALUE) return GetLastError();
    uint32_t status = disk_number_of(device, number);
    CloseHandle(device);
    return status;
}

static uint32_t node_of_interface(const wchar_t *path, DWORD *node) {
    wchar_t instance[MAX_DEVICE_ID_LEN] = {0};
    DEVPROPTYPE type = 0;
    ULONG bytes = sizeof instance;
    if (CM_Get_Device_Interface_PropertyW(path, &DEVPKEY_Device_InstanceId, &type, (PBYTE)instance, &bytes, 0) != CR_SUCCESS) return ERROR_NOT_FOUND;
    return CM_Locate_DevNodeW(node, instance, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS ? 0 : ERROR_NOT_FOUND;
}

uint32_t find_disk_node(uint32_t number, DWORD *node) {
    wchar_t *list = disk_interfaces();
    if (!list) return ERROR_NOT_FOUND;
    uint32_t status = ERROR_NOT_FOUND;
    for (wchar_t *path = list; *path; path += wcslen(path) + 1) {
        uint32_t found = 0;
        if (number_of_interface(path, &found) == 0 && found == number) {
            status = node_of_interface(path, node);
            break;
        }
    }
    free(list);
    return status;
}

static uint32_t extents_of(HANDLE volume, Extents *extents) {
    union {
        VOLUME_DISK_EXTENTS head;
        uint8_t room[sizeof(VOLUME_DISK_EXTENTS) + MAX_EXTENTS * sizeof(DISK_EXTENT)];
    } answer = {0};
    DWORD got = 0;
    if (!DeviceIoControl(volume, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, &answer, sizeof answer, &got, NULL)) return GetLastError();
    if (answer.head.NumberOfDiskExtents > MAX_EXTENTS) return ERROR_MORE_DATA;
    extents->count = answer.head.NumberOfDiskExtents;
    memcpy(extents->items, answer.head.Extents, extents->count * sizeof(DISK_EXTENT));
    return 0;
}

static BOOL is_on_disk(const Extents *extents, uint32_t number) {
    for (DWORD i = 0; i < extents->count; i++) {
        if (extents->items[i].DiskNumber == number) return TRUE;
    }
    return FALSE;
}

static BOOL is_only_on_disk(const Extents *extents, uint32_t number) {
    for (DWORD i = 0; i < extents->count; i++) {
        if (extents->items[i].DiskNumber != number) return FALSE;
    }
    return extents->count > 0;
}

static uint32_t note_system_volume(const wchar_t *device_path, SystemDisks *disks) {
    HANDLE volume = open_quietly(device_path);
    if (volume == INVALID_HANDLE_VALUE) return GetLastError();
    Extents extents = {0};
    uint32_t status = extents_of(volume, &extents);
    CloseHandle(volume);
    if (status) return status;
    if (disks->count + extents.count > ARRAYSIZE(disks->numbers)) return ERROR_MORE_DATA;
    for (DWORD i = 0; i < extents.count; i++) disks->numbers[disks->count++] = extents.items[i].DiskNumber;
    return 0;
}

static uint32_t note_system_path(const wchar_t *path, SystemDisks *disks) {
    wchar_t mount[MAX_PATH] = {0};
    wchar_t volume[VOLUME_NAME_CHARS] = {0};
    if (!GetVolumePathNameW(path, mount, ARRAYSIZE(mount))) return GetLastError();
    if (!GetVolumeNameForVolumeMountPointW(mount, volume, ARRAYSIZE(volume))) return GetLastError();
    size_t length = wcslen(volume);
    if (length && volume[length - 1] == L'\\') volume[length - 1] = 0;
    return note_system_volume(volume, disks);
}

static uint32_t read_registry(const wchar_t *key, const wchar_t *name, DWORD kind, wchar_t **value) {
    DWORD bytes = 0;
    uint32_t status = (uint32_t)RegGetValueW(HKEY_LOCAL_MACHINE, key, name, kind, NULL, NULL, &bytes);
    if (status) return status;
    wchar_t *text = calloc(1, (size_t)bytes + 2 * sizeof *text);
    if (!text) return ERROR_OUTOFMEMORY;
    status = (uint32_t)RegGetValueW(HKEY_LOCAL_MACHINE, key, name, kind, NULL, text, &bytes);
    if (status) {
        free(text);
        return status;
    }
    *value = text;
    return 0;
}

static uint32_t note_page_files(SystemDisks *disks) {
    wchar_t *files = NULL;
    uint32_t status = read_registry(L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management", L"ExistingPageFiles", RRF_RT_REG_MULTI_SZ, &files);
    if (status == ERROR_FILE_NOT_FOUND) return 0;
    if (status) return status;
    for (wchar_t *file = files; *file && !status; file += wcslen(file) + 1) {
        const wchar_t *path = wcsncmp(file, L"\\??\\", 4) == 0 ? file + 4 : file;
        status = note_system_path(path, disks);
    }
    free(files);
    return status;
}

static uint32_t note_boot_partition(SystemDisks *disks) {
    wchar_t *partition = NULL;
    uint32_t status = read_registry(L"SYSTEM\\Setup", L"SystemPartition", RRF_RT_REG_SZ, &partition);
    if (status == ERROR_FILE_NOT_FOUND) return 0;
    if (status) return status;
    wchar_t path[MAX_PATH] = L"\\\\?\\GLOBALROOT";
    status = wcscat_s(path, ARRAYSIZE(path), partition) ? ERROR_BUFFER_OVERFLOW : note_system_volume(path, disks);
    free(partition);
    return status;
}

static void note_known_folder(const KNOWNFOLDERID *folder, SystemDisks *disks) {
    if (disks->count + MAX_EXTENTS > ARRAYSIZE(disks->numbers)) return;
    wchar_t *path = NULL;
    if (SHGetKnownFolderPath(folder, KF_FLAG_DONT_VERIFY, NULL, &path) == S_OK) note_system_path(path, disks);
    CoTaskMemFree(path);
}

static uint32_t find_system_disks(SystemDisks *disks) {
    wchar_t windows[MAX_PATH] = {0};
    if (!GetSystemWindowsDirectoryW(windows, ARRAYSIZE(windows))) return GetLastError();
    uint32_t status = note_system_path(windows, disks);
    if (!status) status = note_boot_partition(disks);
    if (!status) status = note_page_files(disks);
    if (status) return status;
    const KNOWNFOLDERID *own[] = {
        &FOLDERID_Profile, &FOLDERID_Public, &FOLDERID_ProgramData, &FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86, &FOLDERID_Desktop,
        &FOLDERID_Documents, &FOLDERID_Downloads, &FOLDERID_Pictures, &FOLDERID_Music, &FOLDERID_Videos,
    };
    for (size_t i = 0; i < ARRAYSIZE(own); i++) note_known_folder(own[i], disks);
    return 0;
}

static void copy_text(uint8_t *to, size_t room, const uint8_t *from, size_t limit) {
    size_t length = 0;
    while (length + 1 < room && length < limit && from[length]) length++;
    memcpy(to, from, length);
    to[length] = 0;
}

static uint32_t read_descriptor(HANDLE disk, Facts *facts) {
    union {
        STORAGE_DEVICE_DESCRIPTOR head;
        uint8_t room[4096];
    } answer = {0};
    STORAGE_PROPERTY_QUERY query = {.PropertyId = StorageDeviceProperty, .QueryType = PropertyStandardQuery};
    DWORD got = 0;
    if (!DeviceIoControl(disk, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof query, &answer, sizeof answer, &got, NULL)) return GetLastError();
    facts->bus = (uint32_t)answer.head.BusType;
    facts->removable_media = answer.head.RemovableMedia ? 1 : 0;
    DWORD vendor = answer.head.VendorIdOffset;
    DWORD product = answer.head.ProductIdOffset;
    DWORD serial = answer.head.SerialNumberOffset;
    if (vendor && vendor < got) copy_text(facts->vendor, sizeof facts->vendor, answer.room + vendor, got - vendor);
    if (product && product < got) copy_text(facts->product, sizeof facts->product, answer.room + product, got - product);
    if (serial && serial < got) copy_text(facts->serial, sizeof facts->serial, answer.room + serial, got - serial);
    return 0;
}

static uint32_t read_size(HANDLE disk, Facts *facts) {
    union {
        DISK_GEOMETRY_EX head;
        uint8_t room[1024];
    } answer = {0};
    DWORD got = 0;
    if (DeviceIoControl(disk, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0, &answer, sizeof answer, &got, NULL)) {
        facts->size = (uint64_t)answer.head.DiskSize.QuadPart;
        facts->sector = answer.head.Geometry.BytesPerSector;
        return 0;
    }
    DWORD status = GetLastError();
    BOOL is_empty = status == ERROR_NOT_READY || status == ERROR_NO_MEDIA_IN_DRIVE || status == ERROR_MEDIA_CHANGED || status == ERROR_UNRECOGNIZED_MEDIA;
    return is_empty ? 0 : status;
}

static void read_protection(HANDLE disk, Facts *facts) {
    DWORD got = 0;
    if (!DeviceIoControl(disk, IOCTL_DISK_IS_WRITABLE, NULL, 0, NULL, 0, &got, NULL) && GetLastError() == ERROR_WRITE_PROTECT) facts->read_only = 1;
    GET_DISK_ATTRIBUTES attributes = {0};
    if (DeviceIoControl(disk, IOCTL_DISK_GET_DISK_ATTRIBUTES, NULL, 0, &attributes, sizeof attributes, &got, NULL)
        && (attributes.Attributes & (DISK_ATTRIBUTE_READ_ONLY | DISK_ATTRIBUTE_OFFLINE))) facts->read_only = 1;
}

static BOOL holds_hidden_pool(HANDLE disk) {
    size_t room = sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 256 * sizeof(PARTITION_INFORMATION_EX);
    DRIVE_LAYOUT_INFORMATION_EX *layout = calloc(1, room);
    if (!layout) return TRUE;
    DWORD got = 0;
    BOOL is_read = DeviceIoControl(disk, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, layout, (DWORD)room, &got, NULL);
    BOOL is_pool = !is_read && GetLastError() == ERROR_INSUFFICIENT_BUFFER;
    for (DWORD i = 0; is_read && i < layout->PartitionCount; i++) {
        const PARTITION_INFORMATION_EX *part = &layout->PartitionEntry[i];
        if (part->PartitionStyle == PARTITION_STYLE_MBR && part->Mbr.PartitionType == PARTITION_LDM) is_pool = TRUE;
        if (part->PartitionStyle != PARTITION_STYLE_GPT) continue;
        const GUID *type = &part->Gpt.PartitionType;
        if (IsEqualGUID(type, &ldm_metadata) || IsEqualGUID(type, &ldm_data) || IsEqualGUID(type, &storage_pool)) is_pool = TRUE;
    }
    free(layout);
    return is_pool;
}

static uint32_t add_line(uint8_t *lines, size_t room, const wchar_t *line) {
    size_t used = strlen((const char *)lines);
    if (used + 2 >= room) return ERROR_MORE_DATA;
    if (used) lines[used++] = '\n';
    int wrote = WideCharToMultiByte(CP_UTF8, 0, line, -1, (char *)lines + used, (int)(room - used), NULL, NULL);
    return wrote ? 0 : ERROR_MORE_DATA;
}

static void add_volume_name(Facts *facts, const wchar_t *volume) {
    wchar_t name[MAX_PATH + 1] = {0};
    wchar_t kind[MAX_PATH + 1] = {0};
    if (!GetVolumeInformationW(volume, name, ARRAYSIZE(name), NULL, NULL, NULL, kind, ARRAYSIZE(kind))) return;
    if (!*name && !*kind) return;
    wchar_t line[MAX_PATH + 8] = {0};
    wchar_t folders[MAX_PATH] = {0};
    DWORD chars = 0;
    GetVolumePathNamesForVolumeNameW(volume, folders, ARRAYSIZE(folders), &chars);
    BOOL has_letter = folders[0] && folders[1] == L':' && !folders[3];
    swprintf_s(line, ARRAYSIZE(line), has_letter ? L"%ls (%lc:)" : L"%ls", *name ? name : kind, folders[0]);
    add_line(facts->volumes, sizeof facts->volumes, line);
}

static uint32_t add_mounts(Facts *facts, const wchar_t *volume) {
    DWORD chars = 0;
    GetVolumePathNamesForVolumeNameW(volume, NULL, 0, &chars);
    if (!chars) return 0;
    wchar_t *names = calloc((size_t)chars + 1, sizeof *names);
    if (!names) return ERROR_OUTOFMEMORY;
    uint32_t status = 0;
    if (GetVolumePathNamesForVolumeNameW(volume, names, chars, &chars)) {
        for (wchar_t *name = names; *name && !status; name += wcslen(name) + 1) status = add_line(facts->mounts, sizeof facts->mounts, name);
    }
    free(names);
    return status;
}

static uint32_t read_volumes(uint32_t number, Facts *facts) {
    wchar_t name[VOLUME_NAME_CHARS] = {0};
    HANDLE search = FindFirstVolumeW(name, ARRAYSIZE(name));
    if (search == INVALID_HANDLE_VALUE) return GetLastError();
    uint32_t status = 0;
    do {
        wchar_t path[VOLUME_NAME_CHARS] = {0};
        wcscpy_s(path, ARRAYSIZE(path), name);
        size_t length = wcslen(path);
        if (length) path[length - 1] = 0;
        HANDLE volume = open_quietly(path);
        if (volume == INVALID_HANDLE_VALUE) continue;
        Extents extents = {0};
        BOOL is_here = extents_of(volume, &extents) == 0 && is_on_disk(&extents, number);
        CloseHandle(volume);
        if (!is_here) continue;
        if (!is_only_on_disk(&extents, number)) facts->system = 1;
        status = add_mounts(facts, name);
        add_volume_name(facts, name);
    } while (!status && FindNextVolumeW(search, name, ARRAYSIZE(name)));
    FindVolumeClose(search);
    return status;
}

uint32_t find_only_volume(uint32_t number, wchar_t *path) {
    wchar_t name[VOLUME_NAME_CHARS] = {0};
    HANDLE search = FindFirstVolumeW(name, ARRAYSIZE(name));
    if (search == INVALID_HANDLE_VALUE) return GetLastError();
    uint32_t found = 0;
    do {
        size_t length = wcslen(name);
        if (length) name[length - 1] = 0;
        HANDLE volume = open_quietly(name);
        if (volume == INVALID_HANDLE_VALUE) continue;
        Extents extents = {0};
        BOOL is_here = extents_of(volume, &extents) == 0 && is_only_on_disk(&extents, number);
        CloseHandle(volume);
        if (!is_here) continue;
        found++;
        wcscpy_s(path, VOLUME_NAME_CHARS, name);
    } while (FindNextVolumeW(search, name, ARRAYSIZE(name)));
    FindVolumeClose(search);
    return found == 1 ? 0 : ERROR_NOT_FOUND;
}

static uint32_t read_arrival(uint32_t number, Facts *facts) {
    DWORD node = 0;
    uint32_t status = find_disk_node(number, &node);
    if (status) return status;
    FILETIME arrived = {0};
    DEVPROPTYPE type = 0;
    ULONG bytes = sizeof arrived;
    if (CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_LastArrivalDate, &type, (PBYTE)&arrived, &bytes, 0) != CR_SUCCESS) return 0;
    facts->arrival = ((uint64_t)arrived.dwHighDateTime << 32) | arrived.dwLowDateTime;
    return 0;
}

uint32_t describe_disk(HANDLE disk, uint32_t number, Facts *facts) {
    memset(facts, 0, sizeof *facts);
    facts->number = number;
    SystemDisks system = {0};
    uint32_t status = find_system_disks(&system);
    if (!status) status = read_descriptor(disk, facts);
    if (!status) status = read_size(disk, facts);
    if (!status) status = read_volumes(number, facts);
    if (!status) status = read_arrival(number, facts);
    if (status) return status;
    DWORD changes = 0;
    DWORD got = 0;
    if (DeviceIoControl(disk, IOCTL_STORAGE_CHECK_VERIFY2, NULL, 0, &changes, sizeof changes, &got, NULL) && got == sizeof changes) facts->media_changes = changes;
    read_protection(disk, facts);
    for (uint32_t i = 0; i < system.count; i++) {
        if (system.numbers[i] == number) facts->system = 1;
    }
    if (facts->size && holds_hidden_pool(disk)) facts->system = 1;
    return 0;
}

uint32_t bloodetcher_disk_numbers(uint32_t *numbers, size_t room, uint32_t *count) {
    *count = 0;
    wchar_t *list = disk_interfaces();
    if (!list) return ERROR_GEN_FAILURE;
    uint32_t status = 0;
    for (wchar_t *path = list; *path; path += wcslen(path) + 1) {
        uint32_t number = 0;
        if (number_of_interface(path, &number)) continue;
        if (*count == room) {
            status = ERROR_MORE_DATA;
            break;
        }
        numbers[(*count)++] = number;
    }
    free(list);
    return status;
}

uint32_t bloodetcher_describe(uint32_t number, Facts *facts) {
    wchar_t path[40] = {0};
    swprintf_s(path, ARRAYSIZE(path), L"\\\\.\\PhysicalDrive%u", number);
    HANDLE disk = open_quietly(path);
    if (disk == INVALID_HANDLE_VALUE) return GetLastError();
    uint32_t status = describe_disk(disk, number, facts);
    CloseHandle(disk);
    return status;
}

static uint32_t hold_volume(HANDLE volume) {
    DWORD got = 0;
    for (int attempt = 0; attempt < 30; attempt++) {
        if (DeviceIoControl(volume, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &got, NULL)) {
            return DeviceIoControl(volume, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &got, NULL) ? 0 : GetLastError();
        }
        if (GetLastError() != ERROR_ACCESS_DENIED) return GetLastError();
        Sleep(100);
    }
    return ERROR_BUSY;
}

uint32_t hold_volumes_of(uint32_t number, HANDLE *held, uint32_t room, uint32_t *count) {
    wchar_t name[VOLUME_NAME_CHARS] = {0};
    HANDLE search = FindFirstVolumeW(name, ARRAYSIZE(name));
    if (search == INVALID_HANDLE_VALUE) return GetLastError();
    uint32_t status = 0;
    do {
        size_t length = wcslen(name);
        if (length) name[length - 1] = 0;
        HANDLE glance = open_quietly(name);
        if (glance == INVALID_HANDLE_VALUE) continue;
        Extents extents = {0};
        BOOL is_here = extents_of(glance, &extents) == 0 && is_on_disk(&extents, number);
        CloseHandle(glance);
        if (!is_here) continue;
        if (!is_only_on_disk(&extents, number) || *count == room) {
            status = ERROR_NOT_SUPPORTED;
            break;
        }
        HANDLE volume = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (volume == INVALID_HANDLE_VALUE) {
            status = GetLastError();
            break;
        }
        held[(*count)++] = volume;
        status = hold_volume(volume);
    } while (!status && FindNextVolumeW(search, name, ARRAYSIZE(name)));
    FindVolumeClose(search);
    return status;
}
static BOOL is_removable(DWORD node) {
    DWORD capabilities = 0;
    DEVPROPTYPE type = 0;
    ULONG bytes = sizeof capabilities;
    if (CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_Capabilities, &type, (PBYTE)&capabilities, &bytes, 0) != CR_SUCCESS) return FALSE;
    return (capabilities & CM_DEVCAP_REMOVABLE) != 0;
}

uint32_t bloodetcher_eject(uint32_t number) {
    DWORD node = 0;
    DWORD parent = 0;
    uint32_t status = find_disk_node(number, &node);
    if (status) return status;
    if (CM_Get_Parent(&parent, node, 0) == CR_SUCCESS && is_removable(parent)) {
        node = parent;
    } else if (!is_removable(node)) {
        return ERROR_NOT_SUPPORTED;
    }
    for (int attempt = 0; attempt < 10; attempt++) {
        PNP_VETO_TYPE veto = PNP_VetoTypeUnknown;
        wchar_t who[MAX_PATH] = {0};
        CONFIGRET answer = CM_Request_Device_EjectW(node, &veto, who, ARRAYSIZE(who), 0);
        if (answer == CR_SUCCESS && veto == PNP_VetoTypeUnknown) return 0;
        Sleep(500);
    }
    return ERROR_BUSY;
}
