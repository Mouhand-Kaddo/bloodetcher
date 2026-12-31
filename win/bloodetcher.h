#pragma once

#include <sdkddkver.h>
#include <windows.h>
#include <winioctl.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>

#define VOLUME_NAME_CHARS 64
#define MAX_VOLUMES 128
#define MAX_EXTENTS 64

typedef struct Facts {
    uint64_t size;
    uint64_t arrival;
    uint32_t number;
    uint32_t media_changes;
    uint32_t bus;
    uint32_t removable_media;
    uint32_t read_only;
    uint32_t system;
    uint32_t sector;
    uint8_t vendor[128];
    uint8_t product[128];
    uint8_t serial[256];
    uint8_t mounts[4096];
    uint8_t volumes[4096];
} Facts;

uint32_t bloodetcher_ignore_keys(void);
uint32_t describe_disk(HANDLE disk, uint32_t number, Facts *facts);
uint32_t bloodetcher_describe(uint32_t number, Facts *facts);
uint32_t disk_number_of(HANDLE device, uint32_t *number);
uint32_t number_of_open_disk(uint32_t slot, uint32_t *number);
uint32_t bloodetcher_media(uint32_t slot, uint64_t *arrival, uint32_t *changes);
uint32_t find_only_volume(uint32_t number, wchar_t *path);
uint32_t find_disk_node(uint32_t number, DWORD *node);
uint32_t hold_volumes_of(uint32_t number, HANDLE *held, uint32_t room, uint32_t *count);
