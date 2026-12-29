// What the file explorer adds to this backend, and Blood's `ui` does not have: files on the
// clipboard, which other programs can paste, the window's icon, and the colours of KDE's title bar.
// wayland_linux.c includes this file once and calls it where each thing belongs.

// The title bar. This is server-decoration-palette.xml, version 1, of plasma-wayland-protocols,
// written out by hand. Other desktops do not have it, and then nothing happens.

static const struct wl_interface kde_palette_interface;
static const struct wl_interface *kde_create_types[] = { &kde_palette_interface, &wl_surface_interface };
static const struct wl_interface *kde_no_types[] = { NULL };
static const struct wl_message kde_manager_requests[] = { { "create", "no", kde_create_types } };
static const struct wl_message kde_palette_requests[] = { { "set_palette", "s", kde_no_types }, { "release", "", kde_no_types } };
static const struct wl_interface kde_manager_interface = {
    "org_kde_kwin_server_decoration_palette_manager", 1, 1, kde_manager_requests, 0, NULL,
};
static const struct wl_interface kde_palette_interface = {
    "org_kde_kwin_server_decoration_palette", 1, 2, kde_palette_requests, 0, NULL,
};

static char g_title_colors[4096];

// The .colors file the title bar of the next window takes its colours from.
void blood_linux_title_colors(const char *path) {
    snprintf(g_title_colors, sizeof(g_title_colors), "%s", path ? path : "");
}

static struct wl_proxy *title_colors_apply(struct wl_proxy *manager, struct wl_surface *surface) {
    if (!manager || !surface || !g_title_colors[0]) return NULL;
    struct wl_proxy *palette = wl_proxy_marshal_flags(manager, 0, &kde_palette_interface, 1, 0, NULL, surface);
    if (palette) wl_proxy_marshal_flags(palette, 0, NULL, 1, 0, g_title_colors);
    return palette;
}

static void title_colors_release(struct wl_proxy *palette) {
    if (palette) wl_proxy_marshal_flags(palette, 1, NULL, 1, WL_MARSHAL_FLAG_DESTROY);
}

// The window's icon. This is xdg-toplevel-icon-v1.xml, version 1, of wayland-protocols, written out
// by hand. A desktop without it shows the icon of the program's .desktop file, if there is one.

static const struct wl_interface icon_interface;
static const struct wl_interface *icon_create_types[] = { &icon_interface };
static const struct wl_interface *icon_set_types[] = { &xdg_toplevel_interface, &icon_interface };
static const struct wl_interface *icon_buffer_types[] = { &wl_buffer_interface, NULL };
static const struct wl_message icon_manager_requests[] = {
    { "destroy", "", kde_no_types }, { "create_icon", "n", icon_create_types }, { "set_icon", "o?o", icon_set_types },
};
static const struct wl_message icon_manager_events[] = { { "icon_size", "i", kde_no_types }, { "done", "", kde_no_types } };
static const struct wl_message icon_requests[] = {
    { "destroy", "", kde_no_types }, { "set_name", "s", kde_no_types }, { "add_buffer", "oi", icon_buffer_types },
};
static const struct wl_interface icon_manager_interface = {
    "xdg_toplevel_icon_manager_v1", 1, 3, icon_manager_requests, 2, icon_manager_events,
};
static const struct wl_interface icon_interface = { "xdg_toplevel_icon_v1", 1, 3, icon_requests, 0, NULL };

#define ICON_SIZES_MAX 16u
#define ICON_SIDE_MAX  512u

extern int memfd_create(const char *name, unsigned int flags);

static bool write_all(int fd, const uint8_t *data, size_t len) {
    while (len > 0u) {
        ssize_t n = write(fd, data, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        data += n;
        len -= (size_t)n;
    }
    return true;
}

// `data` has one square after another: its side in four bytes, then its pixels as ARGB8888 wants
// them. The icon shows from the next frame on.
static void icon_apply(struct wl_proxy *manager, struct wl_shm *shm, struct xdg_toplevel *top, const uint8_t *data, size_t len) {
    if (!manager || !shm || !top || !data || len > (size_t)INT32_MAX) return;
    size_t at[ICON_SIZES_MAX];
    uint32_t side[ICON_SIZES_MAX], n = 0u;
    for (size_t i = 0u; n < ICON_SIZES_MAX && len - i >= 4u; n++) {
        memcpy(&side[n], data + i, 4u);
        at[n] = i + 4u;
        if (side[n] == 0u || side[n] > ICON_SIDE_MAX || (size_t)side[n] * side[n] * 4u > len - at[n]) break;
        i = at[n] + (size_t)side[n] * side[n] * 4u;
    }
    if (n == 0u) return;
    int fd = memfd_create("window-icon", 1u /* MFD_CLOEXEC */);
    if (fd < 0) return;
    struct wl_shm_pool *pool = write_all(fd, data, len) ? wl_shm_create_pool(shm, fd, (int32_t)len) : NULL;
    close(fd);
    if (!pool) return;
    struct wl_proxy *icon = wl_proxy_marshal_flags(manager, 1, &icon_interface, 1, 0, NULL);
    struct wl_buffer *pixels[ICON_SIZES_MAX] = { NULL };
    for (uint32_t i = 0u; icon && i < n; i++) {
        int32_t s = (int32_t)side[i];
        pixels[i] = wl_shm_pool_create_buffer(pool, (int32_t)at[i], s, s, s * 4, WL_SHM_FORMAT_ARGB8888);
        if (pixels[i]) wl_proxy_marshal_flags(icon, 2, NULL, 1, 0, pixels[i], 1);
    }
    if (icon) {
        wl_proxy_marshal_flags(manager, 2, NULL, 1, 0, top, icon);
        wl_proxy_marshal_flags(icon, 0, NULL, 1, WL_MARSHAL_FLAG_DESTROY);
    }
    for (uint32_t i = 0u; i < n; i++) if (pixels[i]) wl_buffer_destroy(pixels[i]);
    wl_shm_pool_destroy(pool);
}

static void icon_release(struct wl_proxy *manager, struct wl_shm *shm) {
    if (manager) wl_proxy_marshal_flags(manager, 0, NULL, 1, WL_MARSHAL_FLAG_DESTROY);
    if (shm) wl_shm_destroy(shm);
}

// Files on the clipboard. The list of addresses is what most programs read. GNOME has its own
// format, a line with `copy` or `cut` before the addresses, and KDE says `1` when they are cut.

#define FILES_LIST    "text/uri-list"
#define FILES_GNOME   "x-special/gnome-copied-files"
#define FILES_KDE_CUT "application/x-kde-cutselection"

static struct {
    uint8_t               *list, *gnome;
    size_t                 list_len, gnome_len;
    struct wl_data_source *src; // the selection that carries them, NULL until one does
} g_files;

static void files_drop(void) {
    free(g_files.list);
    free(g_files.gnome);
    memset(&g_files, 0, sizeof(g_files));
}

// Files that go with the text of the next clipboard write.
void blood_linux_stage_files(const uint8_t *list, uint64_t list_len, const uint8_t *gnome, uint64_t gnome_len) {
    pthread_mutex_lock(&g_wl_clip_mu);
    files_drop();
    if (list && gnome && list_len > 0u && gnome_len > 0u) {
        g_files.list = malloc((size_t)list_len);
        g_files.gnome = malloc((size_t)gnome_len);
        if (g_files.list && g_files.gnome) {
            memcpy(g_files.list, list, (size_t)list_len);
            memcpy(g_files.gnome, gnome, (size_t)gnome_len);
            g_files.list_len = (size_t)list_len;
            g_files.gnome_len = (size_t)gnome_len;
        } else {
            files_drop();
        }
    }
    pthread_mutex_unlock(&g_wl_clip_mu);
}

// 0 once something else is on the clipboard.
uint32_t blood_linux_files_held(void) {
    pthread_mutex_lock(&g_wl_clip_mu);
    bool held = g_files.list != NULL;
    pthread_mutex_unlock(&g_wl_clip_mu);
    return held ? 1u : 0u;
}

// The caller holds g_wl_clip_mu.
static void files_offer(struct wl_data_source *src) {
    if (!g_files.list || g_files.src) return;
    g_files.src = src;
    wl_data_source_offer(src, FILES_LIST);
    wl_data_source_offer(src, FILES_GNOME);
    if (g_files.gnome_len >= 4u && memcmp(g_files.gnome, "cut\n", 4u) == 0) wl_data_source_offer(src, FILES_KDE_CUT);
}

static void files_forget(struct wl_data_source *src) {
    if (src && g_files.src == src) files_drop();
}

// Snapshot under g_wl_clip_mu so sending can release the lock before writing to the pipe.
static uint8_t *files_snapshot(struct wl_data_source *src, const char *mime, size_t *len) {
    if (!g_files.list || g_files.src != src) return NULL;
    const uint8_t *data;
    size_t size;
    if (strcmp(mime, FILES_LIST) == 0) {
        data = g_files.list;
        size = g_files.list_len;
    } else if (strcmp(mime, FILES_GNOME) == 0) {
        data = g_files.gnome;
        size = g_files.gnome_len;
    } else if (strcmp(mime, FILES_KDE_CUT) == 0) {
        data = (const uint8_t *)"1";
        size = 1u;
    } else {
        return NULL;
    }
    uint8_t *copy = malloc(size);
    if (copy) {
        memcpy(copy, data, size);
        *len = size;
    }
    return copy;
}

static uint8_t files_bit(const char *mime) {
    if (strcmp(mime, FILES_LIST) == 0) return 1u;
    if (strcmp(mime, FILES_GNOME) == 0) return 2u;
    if (strcmp(mime, FILES_KDE_CUT) == 0) return 4u;
    return 0u;
}

// Reads one format of another program's selection. 0 if it does not all come in half a second.
static size_t files_receive(struct wl_display *display, struct wl_data_offer *offer, const char *mime, uint8_t *out, size_t cap) {
    int fds[2];
    if (pipe(fds) != 0) return 0u;
    (void)fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    // The other program writes as it likes, so only our end does not wait.
    (void)fcntl(fds[0], F_SETFL, O_NONBLOCK);
    wl_data_offer_receive(offer, mime, fds[1]);
    close(fds[1]);
    size_t got = 0u;
    bool whole = false;
    uint64_t end = mono_ns() + 500000000uLL;
    if (wl_display_flush(display) >= 0 || errno == EAGAIN) {
        while (!whole && mono_ns() < end) {
            struct pollfd pfd = { .fd = fds[0], .events = POLLIN };
            if (poll(&pfd, 1, 50) <= 0) continue;
            ssize_t n = read(fds[0], out + got, cap - got);
            if (n > 0) got += (size_t)n;
            else if (n == 0) whole = got < cap;
            if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN)) break;
        }
    }
    close(fds[0]);
    return whole ? got : 0u;
}
