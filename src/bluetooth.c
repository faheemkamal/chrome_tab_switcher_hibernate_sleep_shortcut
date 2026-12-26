/*
 * bluetooth.c - battery levels of Bluetooth devices, as Windows reports them.
 *
 * When a Bluetooth headset reports its battery (over the Hands-Free
 * profile, or the LE Battery Service), Windows keeps the percentage in a
 * device property: the number shown in Settings > Bluetooth & devices. It
 * sits on one of the device's profile nodes ("BTHENUM\{0000111e-...}_..."),
 * while the name and the "connected" flag sit on its device node
 * ("BTHENUM\DEV_<address>"). All nodes of one physical device share a
 * container ID, which ties them together.
 *
 * A paired device that is not connected keeps its last level, so only
 * connected devices count. This is read with CfgMgr32 alone: no WinRT, no
 * background service, and cheap enough to repeat every few seconds.
 */
#include "app.h"

#include <cfgmgr32.h>
#include <devpropdef.h>
#include <stdlib.h>
#include <string.h>

/* Battery level Windows keeps for Bluetooth devices (BYTE, 0-100). Not in the SDK headers. */
static const DEVPROPKEY KEY_BATTERY =
    { { 0x104EA319, 0x6EE2, 0x4701, { 0xBD, 0x47, 0x8D, 0xDB, 0xF4, 0x25, 0xBB, 0xE5 } }, 2 };
/* Is the Bluetooth device connected (BOOLEAN), on the BTHENUM\DEV_ / BTHLE\DEV_ node */
static const DEVPROPKEY KEY_CONNECTED =
    { { 0x83DA6326, 0x97A6, 0x4088, { 0x94, 0x53, 0xA1, 0x92, 0x3F, 0x57, 0x3B, 0x29 } }, 15 };
/* DEVPKEY_Device_FriendlyName: the name shown in Settings */
static const DEVPROPKEY KEY_FRIENDLY_NAME =
    { { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 14 };
/* DEVPKEY_Device_DeviceDesc: fallback name */
static const DEVPROPKEY KEY_DEVICE_DESC =
    { { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 2 };
/* DEVPKEY_Device_ContainerId: same for every node of one physical device */
static const DEVPROPKEY KEY_CONTAINER =
    { { 0x8C7ED206, 0x3F8A, 0x4827, { 0xB3, 0xAB, 0xAE, 0x9E, 0x1F, 0xAE, 0xFC, 0x6C } }, 2 };
/* DEVPKEY_Bluetooth_ClassOfDevice (UINT32) */
static const DEVPROPKEY KEY_CLASS_OF_DEVICE =
    { { 0x2BD67D8B, 0x8BEB, 0x48D5, { 0x87, 0xE0, 0x6C, 0xDA, 0x34, 0x28, 0x04, 0x0A } }, 4 };

typedef struct {
    GUID container;
    TpsBtDevice dev;
    BOOL has_device_node;
} Entry;

static BOOL get_prop(DEVINST dn, const DEVPROPKEY *key, DEVPROPTYPE want, void *buf, ULONG size)
{
    DEVPROPTYPE type = 0;
    ULONG len = size;
    return CM_Get_DevNode_PropertyW(dn, key, &type, (PBYTE)buf, &len, 0) == CR_SUCCESS && type == want;
}

static void get_name(DEVINST dn, char *out, size_t outlen)
{
    WCHAR name[128];
    ZeroMemory(name, sizeof name);
    if (!get_prop(dn, &KEY_FRIENDLY_NAME, DEVPROP_TYPE_STRING, name, sizeof name - sizeof(WCHAR)) &&
        !get_prop(dn, &KEY_DEVICE_DESC, DEVPROP_TYPE_STRING, name, sizeof name - sizeof(WCHAR)))
        name[0] = 0;
    name[127] = 0;
    if (!WideCharToMultiByte(CP_UTF8, 0, name, -1, out, (int)outlen, NULL, NULL) && outlen)
        out[0] = 0;
    if (outlen)
        out[outlen - 1] = 0;
}

static BOOL is_device_node(const WCHAR *id, const WCHAR *enumerator)
{
    size_t n = wcslen(enumerator);
    return _wcsnicmp(id, enumerator, n) == 0 && _wcsnicmp(id + n, L"\\DEV_", 5) == 0;
}

static Entry *entry_for(Entry *entries, int *count, int max, const GUID *container)
{
    int i;
    for (i = 0; i < *count; i++)
        if (IsEqualGUID(&entries[i].container, container))
            return &entries[i];
    if (*count >= max)
        return NULL;
    ZeroMemory(&entries[*count], sizeof entries[*count]);
    entries[*count].container = *container;
    entries[*count].dev.connected = -1;
    entries[*count].dev.battery = -1;
    return &entries[(*count)++];
}

static void scan_enumerator(const WCHAR *enumerator, Entry *entries, int *count, int max)
{
    ULONG len = 0;
    WCHAR *ids, *id;
    const ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    static const GUID null_guid = { 0, 0, 0, { 0, 0, 0, 0, 0, 0, 0, 0 } };
    /* the container of the computer itself (local radio services) */
    static const GUID this_pc = { 0x00000000, 0x0000, 0x0000, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF } };

    if (CM_Get_Device_ID_List_SizeW(&len, enumerator, flags) != CR_SUCCESS || len < 2)
        return;
    ids = (WCHAR *)calloc(len + 1, sizeof(WCHAR));
    if (!ids)
        return;
    if (CM_Get_Device_ID_ListW(enumerator, ids, len, flags) != CR_SUCCESS) {
        free(ids);
        return;
    }
    for (id = ids; *id; id += wcslen(id) + 1) {
        DEVINST dn;
        GUID container;
        Entry *e;
        BYTE level;

        if (CM_Locate_DevNodeW(&dn, id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
            continue;
        if (!get_prop(dn, &KEY_CONTAINER, DEVPROP_TYPE_GUID, &container, sizeof container) ||
            IsEqualGUID(&container, &null_guid) || IsEqualGUID(&container, &this_pc))
            continue;
        e = entry_for(entries, count, max, &container);
        if (!e)
            continue;
        if (e->dev.battery < 0 && get_prop(dn, &KEY_BATTERY, DEVPROP_TYPE_BYTE, &level, sizeof level) &&
            level <= 100)
            e->dev.battery = level;
        if (is_device_node(id, enumerator)) {
            /* A dual-mode device can have a classic and an LE device node:
             * connected if either is, named after the first (classic). */
            DEVPROP_BOOLEAN connected;
            UINT32 cod;
            e->has_device_node = TRUE;
            if (!e->dev.name[0])
                get_name(dn, e->dev.name, sizeof e->dev.name);
            if (get_prop(dn, &KEY_CONNECTED, DEVPROP_TYPE_BOOLEAN, &connected, sizeof connected)) {
                if (connected != DEVPROP_FALSE)
                    e->dev.connected = 1;
                else if (e->dev.connected < 0)
                    e->dev.connected = 0;
            }
            if (get_prop(dn, &KEY_CLASS_OF_DEVICE, DEVPROP_TYPE_UINT32, &cod, sizeof cod) &&
                ((cod >> 8) & 0x1F) == 0x04) /* major class: audio/video */
                e->dev.is_audio = 1;
        }
    }
    free(ids);
}

int bt_scan(TpsBtDevice *out, int max)
{
    Entry entries[64];
    int count = 0, n = 0, i;

    scan_enumerator(L"BTHENUM", entries, &count, 64); /* classic Bluetooth */
    scan_enumerator(L"BTHLE", entries, &count, 64);   /* Bluetooth Low Energy */
    for (i = 0; i < count && n < max; i++) {
        if (!entries[i].has_device_node)
            continue; /* only service nodes seen: not a device we can name */
        out[n++] = entries[i].dev;
    }
    return n;
}
