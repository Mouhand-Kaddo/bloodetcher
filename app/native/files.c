#define _GNU_SOURCE
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(__linux__)

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

#define FILES_MIME "text/uri-list"
#define PORTAL_MIME "application/vnd.portal.filetransfer"
#define PORTAL_MIME_OLD "application/vnd.portal.files"
#define HOST_PATH_ATTRIBUTE "user.document-portal.host-path"

enum { FILES_PART, PORTAL_PART, PARTS };
enum { PART_CAPACITY = 1 << 18, PATH_CAPACITY = 8192 };

#define WITHIN_PROGRAM __attribute__((visibility("hidden")))
#define LIBRARY_FUNCTION(name) ((__typeof__(&name))library_function(#name))

static const int64_t PATIENCE_NS = 5000000000;

typedef struct Part {
    bool is_open;
    int fd;
    size_t length;
    char bytes[PART_CAPACITY];
} Part;

typedef struct Handover {
    bool is_active;
    char way;
    int64_t deadline_ns;
    Part parts[PARTS];
} Handover;

static Handover handover;
static bool is_hovering;
static bool is_welcome;

static void *library_function(const char *name) {
    void *found = dlsym(RTLD_NEXT, name);
    if (!found) abort();
    return found;
}

static int64_t now_ns(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

static void close_part(Part *part) {
    if (part->is_open && part->fd >= 0) close(part->fd);
    part->is_open = false;
    part->fd = -1;
}

static void begin_handover(char way) {
    for (int i = 0; i < PARTS; i++) {
        close_part(&handover.parts[i]);
        handover.parts[i].length = 0;
    }
    handover.is_active = true;
    handover.way = way;
    handover.deadline_ns = now_ns() + PATIENCE_NS;
}

static void read_part(Part *part) {
    while (part->is_open && part->fd >= 0) {
        if (part->length == PART_CAPACITY) {
            close_part(part);
            return;
        }
        ssize_t got = read(part->fd, part->bytes + part->length, PART_CAPACITY - part->length);
        if (got > 0) {
            part->length += (size_t)got;
        } else if (got == 0) {
            close_part(part);
        } else if (errno != EINTR) {
            if (errno != EAGAIN) close_part(part);
            return;
        }
    }
}

static void end_transfer(void);

static bool is_complete(void) {
    bool is_late = now_ns() > handover.deadline_ns;
    for (int i = 0; i < PARTS; i++) {
        read_part(&handover.parts[i]);
        if (is_late) close_part(&handover.parts[i]);
        if (handover.parts[i].is_open) return false;
    }
    return true;
}

static size_t first_word(const Part *part) {
    size_t length = 0;
    while (length < part->length && (uint8_t)part->bytes[length] > ' ') length++;
    return length;
}

static bool is_portal_mime(const char *mime) { return strcmp(mime, PORTAL_MIME) == 0 || strcmp(mime, PORTAL_MIME_OLD) == 0; }

#if __has_include(<wayland-client.h>)

#include <wayland-client.h>

enum { OFFER_COUNT = 16, MIME_COUNT = 32, MIME_CAPACITY = 128 };

typedef struct Offer {
    struct wl_data_offer *id;
    const struct wl_data_offer_listener *toolkit;
    void *toolkit_data;
    uint32_t mime_count;
    char mimes[MIME_COUNT][MIME_CAPACITY];
} Offer;

static Offer offers[OFFER_COUNT];
static const struct wl_data_device_listener *toolkit_device;
static struct wl_data_offer *hovering_offer;
static struct wl_data_offer *dropped_offer;
static struct wl_data_offer *copied_offer;

static int listen_in_library(struct wl_proxy *proxy, void (**handlers)(void), void *data) {
    static __typeof__(&wl_proxy_add_listener) listen;
    if (!listen) listen = LIBRARY_FUNCTION(wl_proxy_add_listener);
    return listen(proxy, handlers, data);
}

static Offer *find_offer(struct wl_data_offer *id) {
    for (int i = 0; id && i < OFFER_COUNT; i++) {
        if (offers[i].id == id) return &offers[i];
    }
    return NULL;
}

static void forget_offer(struct wl_data_offer *id) {
    Offer *offer = find_offer(id);
    if (offer) memset(offer, 0, sizeof(*offer));
}

static void destroy_offer(struct wl_data_offer **id) {
    if (!*id) return;
    forget_offer(*id);
    wl_data_offer_destroy(*id);
    *id = NULL;
}

static const char *offered_mime(const Offer *offer, int part) {
    for (uint32_t i = 0; offer && i < offer->mime_count; i++) {
        const char *mime = offer->mimes[i];
        if (part == FILES_PART ? strcmp(mime, FILES_MIME) == 0 : is_portal_mime(mime)) return mime;
    }
    return NULL;
}

static const char *best_mime(const Offer *offer) {
    const char *files = offered_mime(offer, FILES_PART);
    return files ? files : offered_mime(offer, PORTAL_PART);
}

static void on_offer_mime(void *data, struct wl_data_offer *id, const char *mime) {
    (void)data;
    Offer *offer = find_offer(id);
    if (!offer) return;
    if (offer->toolkit) offer->toolkit->offer(offer->toolkit_data, id, mime);
    size_t length = strlen(mime);
    if (offer->mime_count == MIME_COUNT || length >= MIME_CAPACITY) return;
    memcpy(offer->mimes[offer->mime_count++], mime, length + 1);
}

static void on_offer_source_actions(void *data, struct wl_data_offer *id, uint32_t actions) {
    (void)data;
    (void)id;
    (void)actions;
}

static void on_offer_action(void *data, struct wl_data_offer *id, uint32_t action) {
    (void)data;
    (void)id;
    (void)action;
}

static const struct wl_data_offer_listener offer_listener = {
    .offer = on_offer_mime,
    .source_actions = on_offer_source_actions,
    .action = on_offer_action,
};

static void on_data_offer(void *data, struct wl_data_device *device, struct wl_data_offer *id) {
    Offer *room = NULL;
    for (int i = 0; i < OFFER_COUNT && !room; i++) {
        if (!offers[i].id) room = &offers[i];
    }
    if (!room) {
        toolkit_device->data_offer(data, device, id);
        return;
    }
    memset(room, 0, sizeof(*room));
    room->id = id;
    listen_in_library((struct wl_proxy *)id, (void (**)(void)) & offer_listener, NULL);
}

static void on_enter(void *data, struct wl_data_device *device, uint32_t serial, struct wl_surface *surface, wl_fixed_t x,
                     wl_fixed_t y, struct wl_data_offer *id) {
    (void)data;
    (void)device;
    (void)surface;
    (void)x;
    (void)y;
    if (hovering_offer != id) destroy_offer(&hovering_offer);
    hovering_offer = id;
    const char *mime = is_welcome ? best_mime(find_offer(id)) : NULL;
    is_hovering = mime != NULL;
    if (id) wl_data_offer_accept(id, serial, mime);
}

static void on_leave(void *data, struct wl_data_device *device) {
    (void)data;
    (void)device;
    is_hovering = false;
    destroy_offer(&hovering_offer);
}

static void on_motion(void *data, struct wl_data_device *device, uint32_t time, wl_fixed_t x, wl_fixed_t y) {
    (void)data;
    (void)device;
    (void)time;
    (void)x;
    (void)y;
}

static bool receive_offer(struct wl_data_offer *id, char way) {
    const Offer *offer = find_offer(id);
    if (!best_mime(offer)) return false;
    begin_handover(way);
    for (int i = 0; i < PARTS; i++) {
        const char *mime = offered_mime(offer, i);
        int ends[2];
        if (!mime || pipe2(ends, O_CLOEXEC) != 0) continue;
        fcntl(ends[0], F_SETFL, O_NONBLOCK);
        wl_data_offer_receive(id, mime, ends[1]);
        close(ends[1]);
        handover.parts[i].fd = ends[0];
        handover.parts[i].is_open = true;
    }
    return true;
}

static void on_drop(void *data, struct wl_data_device *device) {
    (void)data;
    (void)device;
    bool is_taken = is_hovering && is_welcome;
    is_hovering = false;
    if (is_taken) end_transfer();
    if (is_taken && receive_offer(hovering_offer, 'd')) {
        dropped_offer = hovering_offer;
        hovering_offer = NULL;
    } else {
        destroy_offer(&hovering_offer);
    }
}

static void on_selection(void *data, struct wl_data_device *device, struct wl_data_offer *id) {
    if (copied_offer != id) forget_offer(copied_offer);
    copied_offer = id;
    if (find_offer(id)) toolkit_device->data_offer(data, device, id);
    toolkit_device->selection(data, device, id);
}

static const struct wl_data_device_listener device_listener = {
    .data_offer = on_data_offer,
    .enter = on_enter,
    .leave = on_leave,
    .motion = on_motion,
    .drop = on_drop,
    .selection = on_selection,
};

WITHIN_PROGRAM int wl_proxy_add_listener(struct wl_proxy *proxy, void (**handlers)(void), void *data) {
    const char *kind = wl_proxy_get_class(proxy);
    if (strcmp(kind, "wl_data_device") == 0) {
        toolkit_device = (const struct wl_data_device_listener *)handlers;
        return listen_in_library(proxy, (void (**)(void)) & device_listener, data);
    }
    Offer *offer = strcmp(kind, "wl_data_offer") == 0 ? find_offer((struct wl_data_offer *)proxy) : NULL;
    if (!offer) return listen_in_library(proxy, handlers, data);
    offer->toolkit = (const struct wl_data_offer_listener *)handlers;
    offer->toolkit_data = data;
    for (uint32_t i = 0; i < offer->mime_count; i++) offer->toolkit->offer(data, offer->id, offer->mimes[i]);
    return 0;
}

static void end_wayland_transfer(void) { destroy_offer(&dropped_offer); }
static bool paste_from_wayland(void) { return copied_offer && receive_offer(copied_offer, 'p'); }

#else

static void end_wayland_transfer(void) {}
static bool paste_from_wayland(void) { return false; }

#endif

#if __has_include(<xcb/xcb.h>)

#include <xcb/xcb.h>

enum { XDND_VERSION = 5, OLDEST_XDND = 3, TYPE_COUNT = 64 };

typedef enum Name {
    AWARE,
    ENTER,
    POSITION,
    STATUS,
    LEAVE,
    DROP,
    FINISHED,
    TYPE_LIST,
    ACTION_COPY,
    SELECTION,
    CLIPBOARD,
    FILES_TYPE,
    PORTAL_TYPE,
    PORTAL_TYPE_OLD,
    FILES_PROPERTY,
    PORTAL_PROPERTY,
    NAME_COUNT,
} Name;

static const char *const NAMES[NAME_COUNT] = {
    [AWARE] = "XdndAware",
    [ENTER] = "XdndEnter",
    [POSITION] = "XdndPosition",
    [STATUS] = "XdndStatus",
    [LEAVE] = "XdndLeave",
    [DROP] = "XdndDrop",
    [FINISHED] = "XdndFinished",
    [TYPE_LIST] = "XdndTypeList",
    [ACTION_COPY] = "XdndActionCopy",
    [SELECTION] = "XdndSelection",
    [CLIPBOARD] = "CLIPBOARD",
    [FILES_TYPE] = FILES_MIME,
    [PORTAL_TYPE] = PORTAL_MIME,
    [PORTAL_TYPE_OLD] = PORTAL_MIME_OLD,
    [FILES_PROPERTY] = "BLOODETCHER_FILES",
    [PORTAL_PROPERTY] = "BLOODETCHER_PORTAL",
};

static xcb_connection_t *x_connection;
static xcb_window_t x_window;
static xcb_atom_t atoms[NAME_COUNT];
static xcb_window_t x_source;
static xcb_atom_t x_portal_type;
static bool x_has_files;
static bool x_is_dropping;

static void learn_atoms(xcb_connection_t *connection) {
    xcb_intern_atom_cookie_t asked[NAME_COUNT];
    for (int i = 0; i < NAME_COUNT; i++) asked[i] = xcb_intern_atom(connection, 0, (uint16_t)strlen(NAMES[i]), NAMES[i]);
    for (int i = 0; i < NAME_COUNT; i++) {
        xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(connection, asked[i], NULL);
        atoms[i] = reply ? reply->atom : XCB_ATOM_NONE;
        free(reply);
    }
}

WITHIN_PROGRAM xcb_void_cookie_t xcb_map_window(xcb_connection_t *connection, xcb_window_t window) {
    if (x_connection != connection) learn_atoms(connection);
    x_connection = connection;
    x_window = window;
    uint32_t version = XDND_VERSION;
    if (atoms[AWARE]) xcb_change_property(connection, XCB_PROP_MODE_REPLACE, window, atoms[AWARE], XCB_ATOM_ATOM, 32, 1, &version);
    return LIBRARY_FUNCTION(xcb_map_window)(connection, window);
}

static void answer_source(Name kind, uint32_t second, uint32_t third, uint32_t fifth) {
    xcb_client_message_event_t message = {
        .response_type = XCB_CLIENT_MESSAGE,
        .format = 32,
        .window = x_source,
        .type = atoms[kind],
        .data.data32 = {x_window, second, third, 0, fifth},
    };
    xcb_send_event(x_connection, 0, x_source, XCB_EVENT_MASK_NO_EVENT, (const char *)&message);
    xcb_flush(x_connection);
}

static void note_type(xcb_atom_t type) {
    if (!type) return;
    if (type == atoms[FILES_TYPE]) x_has_files = true;
    if (type == atoms[PORTAL_TYPE] || type == atoms[PORTAL_TYPE_OLD]) x_portal_type = type;
}

static void on_x_enter(const uint32_t *data) {
    x_source = data[0];
    x_has_files = false;
    x_portal_type = XCB_ATOM_NONE;
    if (data[1] >> 24 < OLDEST_XDND) return;
    for (int i = 2; i < 5; i++) note_type(data[i]);
    if (!(data[1] & 1)) return;
    xcb_get_property_cookie_t asked = xcb_get_property(x_connection, 0, x_source, atoms[TYPE_LIST], XCB_ATOM_ATOM, 0, TYPE_COUNT);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(x_connection, asked, NULL);
    if (reply && reply->format == 32) {
        const xcb_atom_t *types = xcb_get_property_value(reply);
        for (int i = 0; i < xcb_get_property_value_length(reply) / 4; i++) note_type(types[i]);
    }
    free(reply);
}

static void ask_for_parts(char way, Name selection, bool wants_files, xcb_atom_t portal_type, xcb_timestamp_t time) {
    begin_handover(way);
    if (wants_files) {
        handover.parts[FILES_PART].is_open = true;
        xcb_convert_selection(x_connection, x_window, atoms[selection], atoms[FILES_TYPE], atoms[FILES_PROPERTY], time);
    }
    if (portal_type) {
        handover.parts[PORTAL_PART].is_open = true;
        xcb_convert_selection(x_connection, x_window, atoms[selection], portal_type, atoms[PORTAL_PROPERTY], time);
    }
    xcb_flush(x_connection);
}

static bool is_x_drag_wanted(void) { return is_welcome && (x_has_files || x_portal_type); }

static bool take_client_message(const xcb_client_message_event_t *message) {
    const uint32_t *data = message->data.data32;
    if (message->format != 32 || message->window != x_window || !message->type) return false;
    if (message->type == atoms[ENTER]) {
        on_x_enter(data);
    } else if (message->type == atoms[POSITION] && data[0] == x_source) {
        is_hovering = is_x_drag_wanted();
        answer_source(STATUS, is_hovering, 0, is_hovering ? atoms[ACTION_COPY] : XCB_ATOM_NONE);
    } else if (message->type == atoms[LEAVE]) {
        is_hovering = false;
    } else if (message->type == atoms[DROP] && data[0] == x_source) {
        is_hovering = false;
        end_transfer();
        x_is_dropping = true;
        begin_handover('d');
        if (is_x_drag_wanted()) {
            ask_for_parts('d', SELECTION, x_has_files, x_portal_type, data[2]);
        } else {
            handover.is_active = false;
            end_transfer();
        }
    } else {
        return false;
    }
    return true;
}

static bool take_selection(const xcb_selection_notify_event_t *notice) {
    bool is_files = notice->target == atoms[FILES_TYPE];
    bool is_portal = notice->target == atoms[PORTAL_TYPE] || notice->target == atoms[PORTAL_TYPE_OLD];
    if (notice->requestor != x_window || !notice->target || !(is_files || is_portal)) return false;
    Part *part = &handover.parts[is_files ? FILES_PART : PORTAL_PART];
    if (notice->property) {
        xcb_get_property_cookie_t asked =
            xcb_get_property(x_connection, 1, x_window, notice->property, XCB_ATOM_ANY, 0, PART_CAPACITY / 4);
        xcb_get_property_reply_t *reply = xcb_get_property_reply(x_connection, asked, NULL);
        if (reply && reply->format == 8 && part->is_open) {
            part->length = (size_t)xcb_get_property_value_length(reply);
            memcpy(part->bytes, xcb_get_property_value(reply), part->length);
        }
        free(reply);
    }
    part->is_open = false;
    return true;
}

WITHIN_PROGRAM xcb_generic_event_t *xcb_poll_for_event(xcb_connection_t *connection) {
    static __typeof__(&xcb_poll_for_event) poll_library;
    if (!poll_library) poll_library = LIBRARY_FUNCTION(xcb_poll_for_event);
    while (true) {
        xcb_generic_event_t *event = poll_library(connection);
        if (!event || connection != x_connection) return event;
        uint8_t kind = event->response_type & 0x7f;
        bool is_taken = (kind == XCB_CLIENT_MESSAGE && take_client_message((const xcb_client_message_event_t *)event)) ||
                        (kind == XCB_SELECTION_NOTIFY && take_selection((const xcb_selection_notify_event_t *)event));
        if (!is_taken) return event;
        free(event);
    }
}

static void end_x_transfer(void) {
    if (!x_is_dropping) return;
    x_is_dropping = false;
    bool is_taken = handover.parts[FILES_PART].length + handover.parts[PORTAL_PART].length > 0;
    answer_source(FINISHED, is_taken, is_taken ? atoms[ACTION_COPY] : XCB_ATOM_NONE, 0);
}

static bool paste_from_x(void) {
    if (!x_connection || !atoms[FILES_TYPE]) return false;
    ask_for_parts('p', CLIPBOARD, true, atoms[PORTAL_TYPE], XCB_CURRENT_TIME);
    return true;
}

#else

static void end_x_transfer(void) {}
static bool paste_from_x(void) { return false; }

#endif

static void end_transfer(void) {
    end_wayland_transfer();
    end_x_transfer();
}

void bloodetcher_files_welcome(uint32_t welcome) { is_welcome = welcome != 0; }

uint32_t bloodetcher_files_hovering(void) { return is_hovering && is_welcome; }

uint32_t bloodetcher_files_arriving(void) { return handover.is_active; }

uint32_t bloodetcher_files_paste(void) {
    if (handover.is_active) return 1;
    return paste_from_wayland() || paste_from_x();
}

int64_t bloodetcher_files_take(uint8_t *out, size_t capacity) {
    if (!handover.is_active || !is_complete()) return -1;
    end_transfer();
    handover.is_active = false;
    const Part *portal = &handover.parts[PORTAL_PART];
    const Part *files = &handover.parts[FILES_PART];
    size_t key_length = first_word(portal);
    if (key_length + files->length + 2 > capacity) return 0;
    out[0] = (uint8_t)handover.way;
    memcpy(out + 1, portal->bytes, key_length);
    out[1 + key_length] = '\n';
    memcpy(out + 2 + key_length, files->bytes, files->length);
    return (int64_t)(key_length + files->length + 2);
}

int64_t bloodetcher_files_host_path(const uint8_t *path, size_t length, uint8_t *out, size_t capacity) {
    char name[PATH_CAPACITY];
    if (length == 0 || length >= sizeof(name) || memchr(path, 0, length)) return -1;
    memcpy(name, path, length);
    name[length] = 0;
    ssize_t found = getxattr(name, HOST_PATH_ATTRIBUTE, out, capacity);
    while (found > 0 && out[found - 1] == 0) found--;
    return found > 0 ? found : -1;
}

#elif !defined(_WIN32)

void bloodetcher_files_welcome(uint32_t welcome) { (void)welcome; }
uint32_t bloodetcher_files_hovering(void) { return 0; }
uint32_t bloodetcher_files_arriving(void) { return 0; }
uint32_t bloodetcher_files_paste(void) { return 0; }

int64_t bloodetcher_files_take(uint8_t *out, size_t capacity) {
    (void)out;
    (void)capacity;
    return -1;
}

int64_t bloodetcher_files_host_path(const uint8_t *path, size_t length, uint8_t *out, size_t capacity) {
    (void)path;
    (void)length;
    (void)out;
    (void)capacity;
    return -1;
}

#endif
