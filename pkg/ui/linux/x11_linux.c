// X11/XCB fallback backend for the Linux ui host (pkg/ui/linux/x11_linux.c):
// window creation, EWMH atoms & state messages, event pumping, and RandR display metrics.
#include "shell_linux.h"

#if UI_LINUX_HAS_SHELL
#ifndef UI_LINUX_SHELL_UNITY
UI_LINUX_DEP_LIB("xcb");
#if UI_LINUX_HAS_XRANDR
UI_LINUX_DEP_LIB("xcb-randr");
#endif
#endif

// Pure X11 key repeat classification (no xcb types) so the host and the unit test share one rule:
// X11 reports repeats as a release immediately followed by a press with the same keycode and time.
static inline bool x11_repeat_consume_press(
    bool *has_rel, uint8_t last_detail, uint32_t last_time,
    bool synthetic, uint8_t detail, uint32_t ev_time, uint32_t current_time
) {
    bool is_rep = !synthetic && ev_time != current_time
        && *has_rel && last_detail == detail && last_time == ev_time;
    *has_rel = false;
    return is_rep;
}

static inline void x11_repeat_record_release(
    bool *has_rel, uint8_t *last_detail, uint32_t *last_time,
    bool no_key, bool synthetic, uint8_t detail, uint32_t ev_time, uint32_t current_time
) {
    if (!no_key && !synthetic && ev_time != current_time) {
        *last_detail = detail;
        *last_time = ev_time;
        *has_rel = true;
    } else {
        *has_rel = false;
    }
}

UI_LINUX_INTERNAL void configure_x11_window_size(LinuxShell *s) {
    if (!s || s->kind != UI_SURFACE_XCB || !s->xcb || !s->xwin) return;
    float es = effective_scale(s);
    long lpw = lroundf((float)s->w_pt * es);
    long lph = lroundf((float)s->h_pt * es);
    uint32_t pw = lpw < 16L ? 16u : (lpw > 65535L ? 65535u : (uint32_t)lpw);
    uint32_t ph = lph < 16L ? 16u : (lph > 65535L ? 65535u : (uint32_t)lph);
    uint32_t vals[2] = { pw, ph };
    xcb_configure_window(s->xcb, s->xwin, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, vals);
    xcb_flush(s->xcb);
}

static inline bool x11_configure_size_pt(uint16_t width_px, uint16_t height_px, float eff_scale, uint32_t *w_out, uint32_t *h_out) {
    if (width_px == 0u || height_px == 0u) return false;
    float es = (isfinite(eff_scale) && eff_scale > 0.0f) ? eff_scale : 1.0f;
    float w_pt = (float)width_px / es;
    float h_pt = (float)height_px / es;
    uint32_t nw = (!isfinite(w_pt) || w_pt >= 16384.0f) ? 16384u : (uint32_t)(lroundf(w_pt) < 1L ? 0L : lroundf(w_pt));
    uint32_t nh = (!isfinite(h_pt) || h_pt >= 16384.0f) ? 16384u : (uint32_t)(lroundf(h_pt) < 1L ? 0L : lroundf(h_pt));
    if (nw < 1u || nh < 1u) return false;
    if (w_out) *w_out = nw;
    if (h_out) *h_out = nh;
    return true;
}

static inline void x11_pack_size_hints(float min_w_pt, float min_h_pt, float eff_scale, uint32_t hints[18]) {
    // ICCCM WM_SIZE_HINTS (18 32-bit fields): flags[0] = PMinSize (1<<4), min_width[5], min_height[6].
    memset(hints, 0, 18u * sizeof(hints[0]));
    bool has_w = isfinite(min_w_pt) && min_w_pt > 0.0f;
    bool has_h = isfinite(min_h_pt) && min_h_pt > 0.0f;
    if (!has_w && !has_h) return;
    float es = (isfinite(eff_scale) && eff_scale > 0.0f) ? eff_scale : 1.0f;
    uint32_t mw = 1u;
    if (has_w) {
        float w_px = ceilf(min_w_pt) * es;
        if (!isfinite(w_px) || w_px >= 65535.0f) mw = 65535u;
        else { long r = lroundf(w_px); mw = r < 1L ? 1u : (uint32_t)r; }
    }
    uint32_t mh = 1u;
    if (has_h) {
        float h_px = ceilf(min_h_pt) * es;
        if (!isfinite(h_px) || h_px >= 65535.0f) mh = 65535u;
        else { long r = lroundf(h_px); mh = r < 1L ? 1u : (uint32_t)r; }
    }
    hints[0] = 1u << 4;
    hints[5] = mw;
    hints[6] = mh;
}

static inline size_t x11_format_wm_class(const char *inst, char buf[512]) {
    size_t pos = 0u;
    bool has_nonspace = false;
    for (size_t i = 0u; inst && inst[i] != '\0' && pos < 254u; i++) {
        unsigned char c = (unsigned char)inst[i];
        if (c >= 0x20u && c <= 0x7Eu) {
            buf[pos++] = (char)c;
            if (c != ' ') has_nonspace = true;
        }
    }
    if (!has_nonspace) { memcpy(buf, "blood", 5u); pos = 5u; }
    size_t ilen = pos;
    buf[pos++] = '\0';
    memcpy(buf + pos, buf, ilen);
    if (buf[pos] >= 'a' && buf[pos] <= 'z') buf[pos] = (char)(buf[pos] - 'a' + 'A');
    pos += ilen;
    buf[pos++] = '\0';
    return pos;
}

static void x11_apply_min_size(LinuxShell *s) {
    uint32_t hints[18];
    x11_pack_size_hints(s->min_w_pt, s->min_h_pt, effective_scale(s), hints);
    if (s->x11_positioned) {
        // Preserve explicit placement across minimum-size changes. Static gravity
        // keeps the client origin fixed when a window manager adds a frame.
        hints[0] |= (1u << 0) | (1u << 9); // USPosition | PWinGravity
        hints[17] = XCB_GRAVITY_STATIC;
    }
    xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin,
                        XCB_ATOM_WM_NORMAL_HINTS, XCB_ATOM_WM_SIZE_HINTS, 32u, 18u, hints);
    xcb_flush(s->xcb);
}

UI_LINUX_INTERNAL void sync_x11_min_size(LinuxShell *s) {
    if (!s || s->kind != UI_SURFACE_XCB || !s->xcb || !s->xwin) return;
    x11_apply_min_size(s);
}

UI_LINUX_INTERNAL bool x11_panel_origin(LinuxShell *s, float *xy) {
    // A window manager can reparent the client; geometry alone is parent-relative.
    xcb_translate_coordinates_reply_t *tr = xcb_translate_coordinates_reply(
        s->xcb, xcb_translate_coordinates(s->xcb, s->xwin, s->xroot, 0, 0), NULL);
    if (!tr || !tr->same_screen) { free(tr); return false; }
    xy[0] = tr->dst_x / s->scale;
    xy[1] = tr->dst_y / s->scale;
    free(tr);
    return true;
}

UI_LINUX_INTERNAL bool x11_set_panel_origin(LinuxShell *s, float x, float y) {
    // Match display metrics: UI zoom changes content size, not screen coordinates.
    float px = roundf(x * s->scale), py = roundf(y * s->scale);
    if (!(px >= INT16_MIN && px <= INT16_MAX && py >= INT16_MIN && py <= INT16_MAX)) return false;
    if (px >= s->xscr_w || py >= s->xscr_h ||
        px + s->w_pt * effective_scale(s) <= 0 || py + s->h_pt * effective_scale(s) <= 0) return false;
    if (!s->x11_positioned) {
        s->x11_positioned = true;
        x11_apply_min_size(s);
    }
    uint32_t values[] = { (uint32_t)(int32_t)px, (uint32_t)(int32_t)py };
    xcb_void_cookie_t move = xcb_configure_window_checked(s->xcb, s->xwin,
        XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, values);
    xcb_generic_error_t *err = xcb_request_check(s->xcb, move);
    if (err) { free(err); return false; }
    return !xcb_connection_has_error(s->xcb);
}

#define X11_CLIP_MAX             (4u * 1024u * 1024u)
#define X11_CLIP_TIMEOUT_NS      100000000uLL
#define X11_CLIP_HARD_TIMEOUT_NS 500000000uLL
#define X11_CLIP_PEND_TTL_NS     1000000000uLL
#define X11_CLIP_INCR_SLOTS      4u
#define X11_CLIP_INCR_TTL_NS     5000000000uLL
#define X11_DND_WAIT_MS          30
#define X11_DND_VISITS           32u
#define X11_DND_WATCH_MAX        4096u

// One transfer of a body too big for one request, as ICCCM 2.7.2 has it: a chunk per property
// delete from the requestor, then a zero-length property, for as long as it is not abandoned.
typedef struct X11ClipIncr {
    xcb_window_t requestor;
    xcb_atom_t   property;
    xcb_atom_t   type;
    uint8_t     *data;
    size_t       len;
    size_t       off;
    uint64_t     start_ns;
    bool         active;
} X11ClipIncr;

typedef struct X11ClipState {
    const LinuxShell *owner;
    xcb_atom_t        atom_clipboard;
    xcb_atom_t        atom_targets;
    xcb_atom_t        atom_utf8;
    xcb_atom_t        atom_text_plain_utf8;
    xcb_atom_t        atom_text_plain;
    xcb_atom_t        atom_uri_list;
    xcb_atom_t        atom_files_gnome;
    xcb_atom_t        atom_files_kde;
    xcb_atom_t        atom_prop;
    xcb_atom_t        atom_incr;
    xcb_atom_t        atom_xdnd_selection, atom_xdnd_aware, atom_xdnd_enter, atom_xdnd_position;
    xcb_atom_t        atom_xdnd_status, atom_xdnd_leave, atom_xdnd_drop, atom_xdnd_finished;
    xcb_atom_t        atom_xdnd_type_list, atom_xdnd_proxy, atom_xdnd_action_copy, atom_xdnd_action_move;
    uint8_t          *buf;
    size_t            len;
    bool              owns_sel;
    bool              has_local;
    uint8_t          *pend;
    size_t            pend_len;
    uint64_t          pend_ns;
    bool              reading;
    bool              read_done;
    bool              read_ok;
    bool              read_incr;
    xcb_atom_t        read_target;
    xcb_atom_t        read_selection;
    uint8_t          *read_buf;
    size_t            read_len;
    size_t            read_cap;
    X11ClipIncr       incr[X11_CLIP_INCR_SLOTS];
    // This window's drag out to another program: the source side of XDND 5.
    bool              dnd_out_active;
    uint8_t           dnd_out_state;   // 0 none, 1 out, 2 finished, 3 cancelled: what drag_out says
    uint8_t           dnd_out_taken;   // the pointer left the window
    uint8_t           dnd_out_copy;
    uint8_t           dnd_out_version; // what the target's XdndAware announced
    uint8_t          *dnd_out_list;
    size_t            dnd_out_list_len;
    uint8_t          *dnd_out_plain;
    size_t            dnd_out_plain_len;
    xcb_window_t      dnd_target;      // the window the drag is over: the drop belongs to it
    xcb_window_t      dnd_deliver;     // where its messages go, a proxy window or dnd_target itself
    bool              dnd_status_wait; // a Position is out and its XdndStatus is not back
    bool              dnd_pos_pending; // the latest position, to send once that status is in
    bool              dnd_target_ok;   // the last XdndStatus takes it
    bool              dnd_drop_waits;  // the button is up, and the drop goes once that status is in
    uint8_t           dnd_asks;        // times it was asked again after the button went up
    xcb_timestamp_t   dnd_drop_time;
    bool              dnd_dropped;     // XdndDrop went out; only XdndFinished or time is left
    int16_t           dnd_root_x, dnd_root_y;
    // What the target was last told: the drop repeats it when it is dropped anywhere else.
    int16_t           dnd_sent_x, dnd_sent_y;
    uint8_t           dnd_sent_copy;
    bool              dnd_sent;
    // XdndSelection, taken with the time of a real event so giving it up cannot take another's.
    xcb_timestamp_t   dnd_sel_time;
    bool              dnd_sel_lost;
    xcb_timestamp_t   dnd_event_time;  // the last pointer event seen, for the selection
    uint64_t          dnd_drop_deadline_ns;
    uint64_t          dnd_check_ns;
    xcb_window_t      dnd_seen;        // what was under the drag at its last motion
    bool              dnd_seen_bad;    // the windows changed between that motion and the look at them
    uint32_t          dnd_look_seq;    // the request that last looked at the windows
    bool              dnd_up;          // the button is up, and what came before the look is still read
    bool              dnd_up_self;     // where it was let go, for the end of that reading
    xcb_window_t      dnd_up_target, dnd_up_deliver;
    uint32_t          dnd_up_version;
    bool              dnd_gone;        // the last check found the button up, and no release yet
    bool              dnd_look_self;   // what that look found: this window, or the window of the screen
    xcb_window_t      dnd_look_top;
    uint32_t          dnd_grab_seq;    // the grab: the pointer's events before it do not say what is under it
    // Each visit to a target has a window of its own as its source, so an answer that comes late, which
    // does not say what it is for, comes to the window of a visit that is over. One is used again once
    // nothing is owed to it.
    struct { xcb_window_t win; bool owed; uint32_t used; } dnd_visits[X11_DND_VISITS];
    xcb_window_t      dnd_visit;
    uint32_t          dnd_visit_count;
    xcb_window_t     *dnd_watched;     // the windows of the screen, whose changes are told during a drag
    uint32_t          dnd_watched_len, dnd_watched_cap;
    uint32_t          dnd_watch_seq;   // the last watch begun: what happened inside a window before is not told
    uint32_t          dnd_event_seq;   // the pointer's event being read
    uint8_t           dnd_ctrl_known;  // a Control key has been seen: dnd_ctrl_key is current
    uint8_t           dnd_ctrl_key;
    // Another program's drag over this window, or this one's own coming back.
    xcb_window_t      dnd_source;
    uint8_t           dnd_version;
    uint8_t           dnd_phase;       // DND_NONE, DND_OVER or DND_DROPPED
    uint8_t           dnd_own;
    uint8_t           dnd_fresh;
    uint8_t           dnd_accepted;
    uint8_t           dnd_said;
    uint8_t           dnd_ok;
    uint8_t           dnd_copy;
    uint8_t          *dnd_uris;
    size_t            dnd_uris_len;
    bool              dnd_need_read;   // the enter had no timestamp that could read it yet
    xcb_timestamp_t   dnd_time;
    uint32_t          dnd_action;
    float             dnd_x, dnd_y;
} X11ClipState;

static pthread_mutex_t g_x11_clip_mu = PTHREAD_MUTEX_INITIALIZER;
static X11ClipState    g_x11_clip[UI_MAX_WINDOWS];

UI_LINUX_INTERNAL uint64_t x11_clipboard_read(LinuxShell *s, uint8_t *out, uint64_t cap);
UI_LINUX_INTERNAL uint64_t x11_clipboard_write(LinuxShell *s, const uint8_t *text, size_t len);

static void x11_dnd_enter(LinuxShell *s, X11ClipState *cs, const xcb_client_message_event_t *cm);
static void x11_dnd_position(LinuxShell *s, X11ClipState *cs, const xcb_client_message_event_t *cm);
static void x11_dnd_status(LinuxShell *s, X11ClipState *cs, const xcb_client_message_event_t *cm);
static void x11_dnd_leave(LinuxShell *s, X11ClipState *cs, const xcb_client_message_event_t *cm);
static void x11_dnd_drop(LinuxShell *s, X11ClipState *cs, const xcb_client_message_event_t *cm);
static void x11_dnd_finished(LinuxShell *s, X11ClipState *cs, const xcb_client_message_event_t *cm);
static void x11_dnd_motion(LinuxShell *s, X11ClipState *cs, int16_t rx, int16_t ry, xcb_timestamp_t time,
    xcb_window_t event, xcb_window_t child);
static void x11_dnd_release(LinuxShell *s, X11ClipState *cs, int16_t rx, int16_t ry, xcb_timestamp_t time,
    xcb_window_t event, xcb_window_t child);
static void x11_dnd_cancel(LinuxShell *s, X11ClipState *cs);
static void x11_dnd_windows_changed(LinuxShell *s, X11ClipState *cs, uint32_t seq);
static void x11_dnd_watch_tree(LinuxShell *s, X11ClipState *cs, xcb_window_t top);
static bool x11_dnd_is_visit(const X11ClipState *cs, xcb_window_t win);
static void x11_dnd_let_go(LinuxShell *s, X11ClipState *cs);

// Whether the button still holds this window's own drag. Once it is up, what is left is between the
// two programs, and the pointer and the keys are the window's again: a later click is only a click.
static bool x11_dnd_held(const X11ClipState *cs) {
    return cs && cs->dnd_out_active && !cs->dnd_dropped && !cs->dnd_drop_waits && !cs->dnd_up
        && !(cs->dnd_own && cs->dnd_phase == DND_DROPPED);
}

// What the app sees of a drag.
typedef struct { uint8_t phase, out, action; float x, y; } X11DndLook;

static X11DndLook x11_dnd_look(const X11ClipState *cs) {
    if (!cs) return (X11DndLook){0};
    return (X11DndLook){ .phase = cs->dnd_phase, .out = cs->dnd_out_state, .action = cs->dnd_action, .x = cs->dnd_x, .y = cs->dnd_y };
}

static X11ClipState *x11_clip_find(const LinuxShell *s) {
    if (!s) return NULL;
    pthread_mutex_lock(&g_x11_clip_mu);
    X11ClipState *found = NULL;
    for (uint32_t i = 0u; i < UI_MAX_WINDOWS; i++) {
        if (g_x11_clip[i].owner == s) { found = &g_x11_clip[i]; break; }
    }
    pthread_mutex_unlock(&g_x11_clip_mu);
    return found;
}

// Caller holds g_x11_clip_mu.
static void x11_clip_free_incr(X11ClipState *cs) {
    for (uint32_t i = 0u; i < X11_CLIP_INCR_SLOTS; i++) {
        free(cs->incr[i].data);
        memset(&cs->incr[i], 0, sizeof(cs->incr[i]));
    }
}

// Caller holds g_x11_clip_mu.
static void x11_clip_free_dnd(X11ClipState *cs) {
    free(cs->dnd_out_list);
    free(cs->dnd_out_plain);
    free(cs->dnd_uris);
    free(cs->dnd_watched);
    cs->dnd_watched = NULL;
    cs->dnd_watched_len = 0u;
    cs->dnd_watched_cap = 0u;
    cs->dnd_out_list = NULL;
    cs->dnd_out_plain = NULL;
    cs->dnd_uris = NULL;
    cs->dnd_out_list_len = 0u;
    cs->dnd_out_plain_len = 0u;
    cs->dnd_uris_len = 0u;
}

static X11ClipState *x11_clip_acquire(const LinuxShell *s) {
    if (!s) return NULL;
    pthread_mutex_lock(&g_x11_clip_mu);
    X11ClipState *slot = NULL;
    for (uint32_t i = 0u; i < UI_MAX_WINDOWS; i++) {
        if (g_x11_clip[i].owner == s) { slot = &g_x11_clip[i]; break; }
        if (!slot && g_x11_clip[i].owner == NULL) slot = &g_x11_clip[i];
    }
    if (slot) {
        free(slot->buf);
        free(slot->pend);
        free(slot->read_buf);
        x11_clip_free_incr(slot);
        x11_clip_free_dnd(slot);
        memset(slot, 0, sizeof(*slot));
        slot->owner = s;
    }
    pthread_mutex_unlock(&g_x11_clip_mu);
    return slot;
}

static void x11_clip_release(const LinuxShell *s) {
    if (!s) return;
    pthread_mutex_lock(&g_x11_clip_mu);
    for (uint32_t i = 0u; i < UI_MAX_WINDOWS; i++) {
        if (g_x11_clip[i].owner == s) {
            if (s->xcb && g_x11_clip[i].dnd_out_active) {
                xcb_ungrab_pointer(s->xcb, XCB_CURRENT_TIME);
                // With the time it was taken with, so a selection another program has since is kept.
                if (!g_x11_clip[i].dnd_sel_lost && g_x11_clip[i].atom_xdnd_selection != XCB_ATOM_NONE) {
                    xcb_set_selection_owner(s->xcb, XCB_WINDOW_NONE,
                                            g_x11_clip[i].atom_xdnd_selection, g_x11_clip[i].dnd_sel_time);
                }
            }
            files_lock();
            files_forget(&g_x11_clip[i]);
            files_unlock();
            free(g_x11_clip[i].buf);
            free(g_x11_clip[i].pend);
            free(g_x11_clip[i].read_buf);
            x11_clip_free_incr(&g_x11_clip[i]);
            x11_clip_free_dnd(&g_x11_clip[i]);
            memset(&g_x11_clip[i], 0, sizeof(g_x11_clip[i]));
            break;
        }
    }
    pthread_mutex_unlock(&g_x11_clip_mu);
}

static void x11_clip_clear_pend(X11ClipState *cs) {
    free(cs->pend);
    cs->pend = NULL;
    cs->pend_len = 0u;
    cs->pend_ns = 0uLL;
}

static uint64_t x11_clip_copy_out(const uint8_t *src, size_t slen, uint8_t *out, uint64_t cap) {
    if (!src || slen == 0u) return 0uLL;
    if (!out || cap == 0uLL) return (uint64_t)slen;
    if ((uint64_t)slen > cap) return 0uLL;
    memcpy(out, src, slen);
    if ((uint64_t)slen < cap) out[slen] = 0u;
    return (uint64_t)slen;
}

// Copies CLIPBOARD directly from another window in this process that owns owner_win, avoiding a
// self-deadlock while polling for SelectionNotify on the thread that would serve SelectionRequest.
static bool x11_clip_copy_peer(
    const LinuxShell *s, xcb_window_t owner_win, xcb_atom_t atom_clipboard,
    uint8_t *out, uint64_t cap, uint64_t *copied_out
) {
    if (owner_win == XCB_WINDOW_NONE) return false;
    bool hit = false;
    uint64_t copied = 0uLL;
    pthread_mutex_lock(&g_x11_clip_mu);
    for (uint32_t i = 0u; i < UI_MAX_WINDOWS; i++) {
        const X11ClipState *pcs = &g_x11_clip[i];
        const LinuxShell *peer = pcs->owner;
        if (peer && peer != s && !atomic_load_explicit(&peer->dead, memory_order_acquire) &&
            peer->xwin == owner_win && pcs->atom_clipboard == atom_clipboard && pcs->owns_sel) {
            copied = x11_clip_copy_out(pcs->buf, pcs->len, out, cap);
            hit = true;
            break;
        }
    }
    pthread_mutex_unlock(&g_x11_clip_mu);
    if (hit && copied_out) *copied_out = copied;
    return hit;
}

static bool x11_clip_append(X11ClipState *cs, const uint8_t *src, size_t n) {
    if (n == 0u) return true;
    if (n > X11_CLIP_MAX - cs->read_len) return false;
    size_t need = cs->read_len + n;
    if (need > cs->read_cap) {
        size_t ncap = cs->read_cap > 0u ? cs->read_cap : 4096u;
        while (ncap < need) {
            if (ncap >= X11_CLIP_MAX / 2u) { ncap = X11_CLIP_MAX; break; }
            ncap *= 2u;
        }
        uint8_t *nbuf = realloc(cs->read_buf, ncap);
        if (!nbuf) return false;
        cs->read_buf = nbuf;
        cs->read_cap = ncap;
    }
    memcpy(cs->read_buf + cs->read_len, src, n);
    cs->read_len = need;
    return true;
}

static void x11_clip_read_prop(LinuxShell *s, X11ClipState *cs, xcb_atom_t prop) {
    xcb_get_property_reply_t *r = xcb_get_property_reply(
        s->xcb,
        xcb_get_property(s->xcb, 1, s->xwin, prop, XCB_GET_PROPERTY_TYPE_ANY, 0u, (X11_CLIP_MAX + 3u) / 4u),
        NULL
    );
    if (!r) {
        cs->read_done = true;
        cs->read_ok = false;
        return;
    }
    if (!cs->read_incr && cs->atom_incr != XCB_ATOM_NONE && r->type == cs->atom_incr) {
        cs->read_incr = true;
        free(r);
        xcb_flush(s->xcb);
        return;
    }
    int vlen = xcb_get_property_value_length(r);
    // INCR chunks are bytes; TARGETS is an array of 32-bit atoms. Both arrive as bytes here.
    if ((r->format != 8u && r->format != 32u) || vlen < 0) {
        free(r);
        cs->read_done = true;
        cs->read_ok = false;
        return;
    }
    if (cs->read_incr && vlen == 0) {
        free(r);
        cs->read_done = true;
        cs->read_ok = true;
        return;
    }
    bool ok = (r->bytes_after == 0u) && x11_clip_append(cs, (const uint8_t *)xcb_get_property_value(r), (size_t)vlen);
    free(r);
    if (!ok) {
        cs->read_done = true;
        cs->read_ok = false;
        return;
    }
    if (!cs->read_incr) {
        cs->read_done = true;
        cs->read_ok = true;
    } else {
        xcb_flush(s->xcb);
    }
}

// Bytes one request can carry, less the request header and some slack.
static size_t x11_clip_request_bytes(const LinuxShell *s) {
    uint64_t units = (uint64_t)xcb_get_maximum_request_length(s->xcb);
    uint64_t bytes = units * 4uLL;
    return bytes > 1024uLL ? (size_t)(bytes - 1024uLL) : 0u;
}

// Whether this window's selection is the one the staged files go with.
static bool x11_clip_files_owned(const X11ClipState *cs) {
    files_lock();
    bool owned = files_owned_by(cs);
    files_unlock();
    return owned;
}

// The bytes of one file format, as Wayland serves them, or NULL when they are not ours.
static uint8_t *x11_clip_files_data(const X11ClipState *cs, xcb_atom_t tgt, size_t *len_out) {
    const char *mime = tgt == cs->atom_uri_list ? FILES_LIST
                     : tgt == cs->atom_files_gnome ? FILES_GNOME
                     : tgt == cs->atom_files_kde ? FILES_KDE_CUT
                     : NULL;
    if (!mime) return NULL;
    files_lock();
    uint8_t *data = files_snapshot(cs, mime, len_out);
    files_unlock();
    return data;
}

// Sends one body, directly when it fits in one request and otherwise by INCR. True when the
// requestor was given the property; the buffer is copied and freed here either way.
static bool x11_clip_send_data(
    LinuxShell *s, X11ClipState *cs, const xcb_selection_request_event_t *sr,
    xcb_atom_t prop, xcb_atom_t type, const uint8_t *data, size_t len
) {
    if (!data || len == 0u || len > X11_CLIP_MAX) return false;
    size_t max = x11_clip_request_bytes(s);
    if (len <= max) {
        xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, sr->requestor, prop, type, 8u, (uint32_t)len, data);
        return true;
    }
    X11ClipIncr *slot = NULL;
    for (uint32_t i = 0u; i < X11_CLIP_INCR_SLOTS; i++) {
        if (!cs->incr[i].active) { slot = &cs->incr[i]; break; }
    }
    // Every slot is busy: the request is refused rather than cutting a live transfer short.
    if (!slot) return false;
    free(slot->data);
    memset(slot, 0, sizeof(*slot));
    slot->data = malloc(len);
    if (!slot->data) return false;
    memcpy(slot->data, data, len);
    slot->requestor = sr->requestor;
    slot->property = prop;
    slot->type = type;
    slot->len = len;
    slot->start_ns = mono_ns();
    slot->active = true;
    uint32_t total = (uint32_t)len;
    xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, sr->requestor, prop, cs->atom_incr, 32u, 1u, &total);
    // The requestor's deletes tell us when to write the next chunk.
    uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE | (cs->dnd_out_active ? XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY : 0u);
    xcb_change_window_attributes(s->xcb, sr->requestor, XCB_CW_EVENT_MASK, &mask);
    return true;
}

// The requestor deleted the property: write the next chunk, or the empty end of the transfer.
static void x11_clip_incr_next(LinuxShell *s, X11ClipState *cs, xcb_window_t win, xcb_atom_t prop) {
    for (uint32_t i = 0u; i < X11_CLIP_INCR_SLOTS; i++) {
        X11ClipIncr *slot = &cs->incr[i];
        if (!slot->active || slot->requestor != win || slot->property != prop) continue;
        if (slot->off >= slot->len) {
            xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, win, prop, slot->type, 8u, 0u, NULL);
            free(slot->data);
            memset(slot, 0, sizeof(*slot));
            xcb_flush(s->xcb);
            return;
        }
        size_t chunk = slot->len - slot->off;
        size_t max = x11_clip_request_bytes(s);
        if (max > 0u && chunk > max) chunk = max;
        xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, win, prop, slot->type, 8u, (uint32_t)chunk, slot->data + slot->off);
        slot->off += chunk;
        slot->start_ns = mono_ns();
        xcb_flush(s->xcb);
        return;
    }
}

// A requestor that goes away or stops reading must not keep the body.
static void x11_clip_incr_sweep(X11ClipState *cs) {
    uint64_t now = mono_ns();
    for (uint32_t i = 0u; i < X11_CLIP_INCR_SLOTS; i++) {
        X11ClipIncr *slot = &cs->incr[i];
        if (!slot->active || now - slot->start_ns <= X11_CLIP_INCR_TTL_NS) continue;
        free(slot->data);
        memset(slot, 0, sizeof(*slot));
    }
}

static bool x11_clip_is_file_target(const X11ClipState *cs, xcb_atom_t tgt) {
    return tgt != XCB_ATOM_NONE
        && (tgt == cs->atom_uri_list || tgt == cs->atom_files_gnome || tgt == cs->atom_files_kde);
}

static bool x11_clip_is_text_target(const X11ClipState *cs, xcb_atom_t tgt) {
    if (tgt == XCB_ATOM_NONE) return false;
    return tgt == cs->atom_utf8
        || tgt == cs->atom_text_plain_utf8
        || tgt == cs->atom_text_plain
        || tgt == XCB_ATOM_STRING;
}

static void x11_clip_handle_request(LinuxShell *s, X11ClipState *cs, const xcb_selection_request_event_t *sr) {
    if (!sr || sr->requestor == XCB_WINDOW_NONE) return;
    xcb_selection_notify_event_t notify;
    memset(&notify, 0, sizeof(notify));
    notify.response_type = XCB_SELECTION_NOTIFY;
    notify.time = sr->time;
    notify.requestor = sr->requestor;
    notify.selection = sr->selection;
    notify.target = sr->target;
    notify.property = XCB_ATOM_NONE;
    bool clipboard = cs && cs->owns_sel && cs->atom_clipboard != XCB_ATOM_NONE
                  && sr->selection == cs->atom_clipboard;
    bool xdnd = cs && cs->dnd_out_active && cs->atom_xdnd_selection != XCB_ATOM_NONE
             && sr->selection == cs->atom_xdnd_selection;
    if (clipboard || xdnd) {
        xcb_atom_t prop = sr->property != XCB_ATOM_NONE ? sr->property : sr->target;
        bool files = clipboard && x11_clip_files_owned(cs);
        bool plain = xdnd && cs->dnd_out_plain && cs->dnd_out_plain_len > 0u;
        if (sr->target == cs->atom_targets && cs->atom_targets != XCB_ATOM_NONE) {
            xcb_atom_t cand[9] = {
                cs->atom_targets,
                xdnd ? cs->atom_uri_list : XCB_ATOM_NONE,
                (clipboard || plain) ? cs->atom_utf8 : XCB_ATOM_NONE,
                (clipboard || plain) ? cs->atom_text_plain_utf8 : XCB_ATOM_NONE,
                (clipboard || plain) ? cs->atom_text_plain : XCB_ATOM_NONE,
                (clipboard || plain) ? XCB_ATOM_STRING : XCB_ATOM_NONE,
                files ? cs->atom_uri_list : XCB_ATOM_NONE,
                files ? cs->atom_files_gnome : XCB_ATOM_NONE,
                files ? cs->atom_files_kde : XCB_ATOM_NONE,
            };
            xcb_atom_t atoms[9];
            uint32_t na = 0u;
            for (uint32_t i = 0u; i < 9u; i++) {
                if (cand[i] != XCB_ATOM_NONE) atoms[na++] = cand[i];
            }
            xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, sr->requestor, prop, XCB_ATOM_ATOM, 32u, na, atoms);
            notify.property = prop;
        } else if (xdnd && sr->target == cs->atom_uri_list && cs->dnd_out_list && cs->dnd_out_list_len > 0u) {
            if (x11_clip_send_data(s, cs, sr, prop, sr->target, cs->dnd_out_list, cs->dnd_out_list_len)) notify.property = prop;
        } else if (xdnd && plain && x11_clip_is_text_target(cs, sr->target)) {
            if (x11_clip_send_data(s, cs, sr, prop, sr->target, cs->dnd_out_plain, cs->dnd_out_plain_len)) notify.property = prop;
        } else if (clipboard && x11_clip_is_text_target(cs, sr->target) && cs->buf && cs->len > 0u) {
            if (x11_clip_send_data(s, cs, sr, prop, sr->target, cs->buf, cs->len)) notify.property = prop;
        } else if (files && x11_clip_is_file_target(cs, sr->target)) {
            size_t flen = 0u;
            uint8_t *data = x11_clip_files_data(cs, sr->target, &flen);
            if (data) {
                if (x11_clip_send_data(s, cs, sr, prop, sr->target, data, flen)) notify.property = prop;
                free(data);
            }
        }
    }
    xcb_send_event(s->xcb, 0, sr->requestor, XCB_EVENT_MASK_NO_EVENT, (const char *)&notify);
    xcb_flush(s->xcb);
}

static xcb_atom_t intern(xcb_connection_t *c, const char *name) {
    xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, (uint16_t)strlen(name), name), NULL);
    xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
    free(r);
    return a;
}

static void x11_set_identity(LinuxShell *s) {
    // EWMH §5.13 requires WM_CLIENT_MACHINE (no trailing NUL) whenever _NET_WM_PID is published.
    char host[256];
    if (gethostname(host, sizeof(host) - 1u) == 0) {
        host[sizeof(host) - 1u] = '\0';
        size_t hlen = strlen(host);
        if (hlen > 0u) {
            xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin,
                                XCB_ATOM_WM_CLIENT_MACHINE, XCB_ATOM_STRING, 8u, (uint32_t)hlen, host);
            xcb_atom_t net_wm_pid = intern(s->xcb, "_NET_WM_PID");
            if (net_wm_pid != XCB_ATOM_NONE) {
                uint32_t pid = (uint32_t)getpid();
                xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin,
                                    net_wm_pid, XCB_ATOM_CARDINAL, 32u, 1u, &pid);
            }
        }
    }
    char exe_path[PATH_MAX];
    const char *inst = "blood";
    ssize_t n = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1u);
    if (n > 0) {
        exe_path[n] = '\0';
        const char *slash = strrchr(exe_path, '/');
        const char *base = slash ? slash + 1 : exe_path;
        if (base[0] != '\0') inst = base;
    }
    // ICCCM WM_CLASS: two consecutive NUL-terminated STRINGs (instance\0Class\0) derived from the
    // executable name so multiple windows of the same app share a stable class.
    char buf[512];
    size_t pos = x11_format_wm_class(inst, buf);
    xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8u, (uint32_t)pos, buf);
}

// Pure X11 core keyboard-mapping lookup (X11 protocol section 5 + negotiated XKB group bits in
// state[14:13]) and `_XKB_RULES_NAMES` parsing. Kept free of xcb types so linux_shell_tests runs
// them everywhere. Sets `*override_out = true` when the live row overrides XKB (including 0 for
// an explicitly cleared key or unshifted `[NoSymbol, sym]`), and `false` to keep `xkb_sym`.
enum { X11_LOCK_NONE = 0u, X11_LOCK_CAPS = 1u, X11_LOCK_SHIFT = 2u };

static inline uint8_t x11_effective_lock_mode(
    bool mods_valid, uint8_t lock_mode, bool has_xkb, bool lock_map_empty, bool shifted_caps_only
) {
    if (!mods_valid) return X11_LOCK_CAPS;
    if (lock_mode == X11_LOCK_NONE && has_xkb && lock_map_empty && shifted_caps_only) {
        return X11_LOCK_CAPS;
    }
    return lock_mode;
}

static inline bool x11_is_keypad_keysym(uint32_t sym) {
    return sym >= 0xFF80u && sym <= 0xFFBDu;
}

static inline uint32_t x11_effective_group(uint16_t state, bool has_xkb, uint8_t mode_switch_mask) {
    if (has_xkb) return (uint32_t)((state >> 13u) & 3u);
    return (mode_switch_mask != 0u && (state & (uint16_t)mode_switch_mask) != 0u) ? 1u : 0u;
}

// When `target` is outside `preserve_mask`, prefer `live & ~preserve_mask` if non-zero so a
// preserved Alt/Super bit alone never triggers a selector sharing that modifier bit.
static inline uint8_t x11_prefer_unpreserved(uint8_t live, uint8_t target, uint8_t preserve_mask) {
    uint8_t unpres = (uint8_t)(live & (uint8_t)(~preserve_mask));
    return ((target & preserve_mask) == 0u && unpres != 0u) ? unpres : live;
}

// Remap live Num_Lock, ISO_Level3_Shift, and ISO_Level5_Shift bits onto XKB's compiled modifier
// bits before updating `xkb_state`, using the live `preserve_mask` (Shift|Lock|Control plus
// Mod1..Mod5 bits still carrying Alt/Meta/Super/Hyper in Group 0).
static inline uint8_t x11_translate_xkb_mods(
    uint8_t state_mods, const uint8_t live[3], const uint8_t xkb[3], uint8_t preserve_mask, uint8_t lock_mode
) {
    uint8_t clear = 0u;
    uint8_t set = 0u;
    for (uint32_t i = 0u; i < 3u; i++) {
        if (xkb[i] == 0u) continue;
        uint8_t src = x11_prefer_unpreserved(live[i], xkb[i], preserve_mask);
        if (src != xkb[i]) clear |= (uint8_t)(src | xkb[i]);
        if ((state_mods & src) != 0u) set |= xkb[i];
    }
    uint8_t out = clear == 0u
        ? state_mods
        : (uint8_t)((state_mods & (uint8_t)(~(clear & (uint8_t)(~preserve_mask)))) | set);
    if ((out & 2u) != 0u) {
        if (lock_mode == X11_LOCK_SHIFT) out = (uint8_t)((out & (uint8_t)(~2u)) | 1u);
        else if (lock_mode == X11_LOCK_NONE) out = (uint8_t)(out & (uint8_t)(~2u));
    }
    return out;
}

static inline bool x11_rows_match(
    uint32_t s0, uint32_t s1, uint32_t xkb_l0, uint32_t xkb_l1, bool allow_dup_l1,
    uint32_t (*to_lower)(uint32_t), uint32_t (*to_upper)(uint32_t)
) {
    return (s0 == xkb_l0 && s1 == xkb_l1)
        || (xkb_l1 == 0u && s0 == xkb_l0 && (s1 == 0u || (allow_dup_l1 && s1 == xkb_l0)))
        || (s1 == 0u && s0 != 0u && to_lower(s0) == xkb_l0 && to_upper(s0) == xkb_l1);
}

static inline bool x11_no_high_cols(const uint32_t *syms, uint8_t per) {
    for (uint8_t col = 4u; col < per; col++) {
        if (syms[col] != 0u) return false;
    }
    return true;
}

// Whether `syms` is an unambiguous single 2-level remap (non-empty pair 0, pair 1 empty or equal
// to pair 0, columns 4+ all zero) whose pair 0 differs from compiled group 0 `(g0_l0, g0_l1)`.
// `has_g0` distinguishes a known empty compiled group-0 base (`[NoSymbol, NoSymbol, ...]`) from
// an unavailable or multi-keysym layout 0.
static inline bool x11_is_unambiguous_g0_remap(
    const uint32_t *syms, uint8_t per, bool has_g0, uint32_t g0_l0, uint32_t g0_l1, bool g0_one_level,
    uint32_t (*to_lower)(uint32_t), uint32_t (*to_upper)(uint32_t)
) {
    if (!syms || per == 0u || !has_g0 || !x11_no_high_cols(syms, per)) return false;
    uint32_t p0 = syms[0];
    uint32_t p1 = per > 1u ? syms[1] : 0u;
    if (p0 == 0u && p1 == 0u) return false;
    uint32_t p2 = per > 2u ? syms[2] : 0u;
    uint32_t p3 = per > 3u ? syms[3] : 0u;
    if (!((p2 == 0u && p3 == 0u) || (p2 == p0 && p3 == p1))) return false;
    return !x11_rows_match(p0, p1, g0_l0, g0_l1, g0_one_level, to_lower, to_upper);
}

static inline bool x11_clamp_keycode_range(
    uint8_t min_kc, uint8_t max_kc, uint8_t req_first, uint8_t req_count,
    uint8_t *first_out, uint8_t *count_out, uint8_t *total_out
) {
    if (min_kc < 8u || max_kc < min_kc || req_count == 0u || !first_out || !count_out || !total_out) return false;
    uint32_t min_u = (uint32_t)min_kc;
    uint32_t end_u = (uint32_t)max_kc + 1u;
    uint32_t lo_u = (uint32_t)req_first < min_u ? min_u : (uint32_t)req_first;
    uint32_t hi_u = (uint32_t)req_first + (uint32_t)req_count;
    if (hi_u > end_u) hi_u = end_u;
    if (hi_u <= lo_u) return false;
    *first_out = (uint8_t)lo_u;
    *count_out = (uint8_t)(hi_u - lo_u);
    *total_out = (uint8_t)(end_u - min_u);
    return true;
}

static inline bool x11_prop_reply_valid(
    uint32_t type, uint32_t want_type, uint8_t format, uint32_t bytes_after,
    int rlen, bool has_val, uint32_t reply_len_words
) {
    return type == want_type && format == 8u && bytes_after == 0u
        && has_val && rlen > 0 && rlen <= 1023
        && (uint64_t)rlen <= (uint64_t)reply_len_words * 4uLL;
}

static inline bool x11_keymap_reply_valid(
    uint8_t count, uint8_t per, int slen, bool has_syms, uint32_t reply_len_words
) {
    if (count == 0u || per == 0u || !has_syms || slen < 0) return false;
    uint64_t need = (uint64_t)count * (uint64_t)per;
    return (uint64_t)slen >= need && need * sizeof(uint32_t) <= (uint64_t)reply_len_words * 4uLL;
}

static inline bool x11_modmap_reply_valid(uint8_t kpm, int klen, bool has_kcs, uint32_t reply_len_words) {
    if (kpm == 0u) return true;
    return has_kcs && klen >= 8 * (int)kpm && (uint64_t)kpm * 8uLL <= (uint64_t)reply_len_words * 4uLL;
}

static inline uint32_t x11_core_keysym_pick(
    const uint32_t *syms, uint8_t per, uint16_t state,
    uint8_t num_lock_mask, uint8_t mode_switch_mask, uint8_t lock_mode,
    bool has_xkb, uint32_t xkb_sym,
    bool has_xkb_lay, bool has_xkb_base, uint32_t xkb_l0, uint32_t xkb_l1, bool xkb_one_level,
    bool has_g0, uint32_t g0_l0, uint32_t g0_l1, bool g0_one_level, uint8_t level3_mask,
    uint32_t (*to_lower)(uint32_t), uint32_t (*to_upper)(uint32_t),
    bool *override_out
) {
    if (override_out) *override_out = false;
    if (!syms || per == 0u || !to_lower || !to_upper) return 0u;
    // Check for an entirely zero row across all columns before the level-3/group-2 early returns so
    // an unbound key (e.g. `xmodmap`) suppresses stale XKB output even under AltGr or group 2/3,
    // while rows that still hold symbols in later columns keep their XKB resolution.
    bool all_zero = true;
    for (uint8_t col = 0u; col < per; col++) {
        if (syms[col] != 0u) { all_zero = false; break; }
    }
    if (all_zero) {
        if (override_out) *override_out = true;
        return 0u;
    }
    uint32_t raw_group = x11_effective_group(state, has_xkb, mode_switch_mask);
    bool xkb_lay_known = has_xkb_lay || has_xkb_base;
    bool keep_empty_pair = (has_xkb_lay && !has_xkb_base) || (has_xkb_base && xkb_l0 == 0u && xkb_l1 == 0u);
    bool g0_remap = (raw_group >= 1u)
        && x11_is_unambiguous_g0_remap(syms, per, has_g0, g0_l0, g0_l1, g0_one_level, to_lower, to_upper);
    // Level-3/5 shifts (e.g. AltGr) live in variable core columns under XKB; the caller sets
    // `level3_mask` only when XKB resolved level >= 2 for this key. Still override when the live
    // row is an unambiguous two-level remap differing from compiled group 0 (groups 1..3), or in
    // group 0/1 when columns 4+ are all zero and the active pair changed away from XKB (e.g.
    // remapping a 4-level key to `[é, É]` when Num_Lock shares Mod5). Otherwise, without
    // `libxkbcommon-x11` / `XkbGetMap`, single-key live AltGr remaps leaving `_XKB_RULES_NAMES`
    // unchanged stay on XKB until a rules-names reload.
    if (has_xkb && level3_mask != 0u && (state & (uint16_t)level3_mask) != 0u && xkb_sym != 0u) {
        bool changed_two_level = g0_remap;
        if (!changed_two_level && raw_group < 2u && x11_no_high_cols(syms, per)) {
            uint32_t b0 = raw_group * 2u;
            uint32_t c0 = (b0 < (uint32_t)per) ? syms[b0] : 0u;
            uint32_t c1 = (b0 + 1u < (uint32_t)per) ? syms[b0 + 1u] : 0u;
            if (c0 == 0u && c1 == 0u && b0 != 0u && !keep_empty_pair) {
                c0 = syms[0];
                c1 = per > 1u ? syms[1] : 0u;
            }
            if (has_xkb_base && !x11_rows_match(c0, c1, xkb_l0, xkb_l1, xkb_one_level, to_lower, to_upper)) {
                changed_two_level = true;
            }
        }
        if (!changed_two_level) return 0u;
    }
    uint32_t group = raw_group;
    // Under XKB core-compat, columns 0..3 hold groups 0 and 1 (unshifted/shifted), while columns 4+
    // can carry levels 3..4 of an earlier four-level layout (e.g. `de,us,ru`). Keep XKB for groups
    // 2+ whenever XKB resolved a symbol or defines the active layout (including an empty base),
    // unless the live row is an unambiguous single 2-level remap differing from compiled group 0.
    if (group >= 2u) {
        if ((xkb_sym != 0u || xkb_lay_known) && !g0_remap) return 0u;
        group = 0u;
    }
    uint32_t base = group * 2u;
    uint32_t s0 = (base < (uint32_t)per) ? syms[base] : 0u;
    uint32_t s1 = (base + 1u < (uint32_t)per) ? syms[base + 1u] : 0u;
    if (s0 == 0u && s1 == 0u) {
        if (!g0_remap && keep_empty_pair) return 0u;
        if (base != 0u) {
            s0 = syms[0];
            s1 = per > 1u ? syms[1] : 0u;
        }
    }
    if (s0 == 0u && s1 == 0u) {
        if (override_out) *override_out = true;
        return 0u;
    }
    // When the live core row matches compiled XKB levels 0..1 (and was not already confirmed as
    // an unambiguous group 1..3 remap against compiled group 0), keep XKB's resolved symbol (even
    // when `xkb_sym == 0`, e.g. Shift on an unchanged `[a, NoSymbol]`). Gate `s1 == xkb_l0` on
    // `xkb_one_level` so `[a, a]` matches `[a, NoSymbol]` only for genuine 1-level compiled keys.
    if (!g0_remap && has_xkb_base && x11_rows_match(s0, s1, xkb_l0, xkb_l1, xkb_one_level, to_lower, to_upper)) return 0u;
    if (s1 == 0u) {
        uint32_t lo = to_lower(s0);
        uint32_t hi = to_upper(s0);
        if (lo != hi) { s0 = lo; s1 = hi; } else { s1 = s0; }
    }
    if (override_out) *override_out = true;
    bool lock = (state & 2u) != 0u;
    bool shift_lock = lock && lock_mode == X11_LOCK_SHIFT;
    bool caps_lock = lock && lock_mode == X11_LOCK_CAPS;
    bool shift = ((state & 1u) != 0u) || shift_lock;
    bool num = num_lock_mask != 0u && (state & (uint16_t)num_lock_mask) != 0u;
    if (num && (x11_is_keypad_keysym(s0) || x11_is_keypad_keysym(s1))) {
        return shift ? s0 : s1;
    }
    if (shift) return caps_lock ? to_lower(s1) : s1;
    return caps_lock ? to_upper(s0) : s0;
}

static inline bool x11_parse_xkb_rules_names(
    const char *raw, size_t len, char *buf, size_t cap, const char *out[5]
) {
    if (!buf || cap == 0u || !out) return false;
    for (size_t i = 0u; i < 5u; i++) out[i] = NULL;
    if (!raw || len == 0u || len >= cap) { buf[0] = '\0'; return false; }
    memcpy(buf, raw, len);
    buf[len] = '\0';
    size_t pos = 0u;
    bool any = false;
    for (size_t idx = 0u; idx < 5u && pos < len; idx++) {
        size_t flen = strlen(buf + pos);
        if (flen > 0u) { out[idx] = buf + pos; any = true; }
        else if (idx == 4u) { out[idx] = buf + pos; }
        pos += flen + 1u;
    }
    if (!any) out[4] = NULL;
    return any;
}

// --- X11 keyboard mapping (xcb) ---
_Static_assert(sizeof(xcb_keysym_t) == sizeof(uint32_t) && sizeof(xkb_keysym_t) == sizeof(uint32_t), "keysym must be 32-bit");

// XKB 1.0 wire events (NewKeyboardNotify=0, MapNotify=1), using only core libxcb (no xcb-xkb dep).
typedef struct {
    uint8_t  response_type, xkb_type;
    uint16_t sequence;
    uint32_t time;
    uint8_t  device_id, old_device_id, min_key_code, max_key_code, old_min_key, old_max_key, req_major, req_minor;
    uint16_t changed;
} XkbNewKbdNotifyWire;

typedef struct {
    uint8_t  response_type, xkb_type;
    uint16_t sequence;
    uint32_t time;
    uint8_t  device_id, ptr_btn_acts;
    uint16_t changed;
    uint8_t  min_key_code, max_key_code, first_type, n_types, first_key_sym, n_key_syms;
} XkbMapNotifyWire;

typedef struct {
    uint8_t  response_type, xkb_type;
    uint16_t sequence;
    uint32_t time;
    uint8_t  device_id, mods, base_mods, latched_mods, locked_mods, group;
    int16_t  base_group, latched_group;
    uint8_t  locked_group, compat_state, grab_mods, compat_grab_mods, lookup_mods, compat_lookup_mods;
    uint16_t ptr_btn_state, changed;
    uint8_t  keycode, event_type, req_major, req_minor;
} XkbStateNotifyWire;

_Static_assert(sizeof(XkbNewKbdNotifyWire) <= 32u && sizeof(XkbMapNotifyWire) <= 32u, "xkb event fits 32B");
_Static_assert(sizeof(XkbStateNotifyWire) == 32u, "XkbStateNotify size");
enum {
    X11_XKB_KEY_SYMS_MASK = 0x0002u,
    X11_XKB_MOD_MAP_MASK = 0x0004u,
    X11_XKB_NKN_KEYCODES_MASK = 0x0001u,
    X11_XKB_NKN_DEVICE_ID_MASK = 0x0004u,
    X11_XKB_STATE_MOD_MASK = 0x0001u,
};

// Negotiate XKB 1.0 on this connection so KeyPress.state carries real group bits [14:13] instead
// of core compatibility modifiers, then select NewKeyboardNotify, MapNotify (KeySyms | ModMap),
// and StateNotify (ModifierState) before reading initial state with XkbGetState.
static void x11_init_xkb_ext(LinuxShell *s) {
    static xcb_extension_t xkb_ext = { "XKEYBOARD", 0 };
    if (!s || !s->xcb) return;
    const xcb_query_extension_reply_t *qr = xcb_get_extension_data(s->xcb, &xkb_ext);
    if (!qr || !qr->present) return;
    struct { uint8_t major, minor; uint16_t len, want_maj, want_min; } use_req = { qr->major_opcode, 0u, 2u, 1u, 0u };
    _Static_assert(sizeof(use_req) == 8u, "XkbUseExtension size");
    const xcb_protocol_request_t umeta = { .count = 1u, .ext = &xkb_ext, .opcode = 0u, .isvoid = 0u };
    struct iovec up[3] = { { 0 }, { 0 }, { &use_req, sizeof(use_req) } };
    unsigned int useq = xcb_send_request(s->xcb, XCB_REQUEST_CHECKED, &up[2], &umeta);
    xcb_generic_error_t *uerr = NULL;
    uint8_t *urep = (uint8_t *)xcb_wait_for_reply(s->xcb, useq, &uerr);
    bool ok = (!uerr && urep && urep[0] == 1u && urep[1] != 0u);
    free(urep);
    free(uerr);
    if (!ok) return;
    s->x11_has_xkb = true;
    if (s->no_key) return;
    // affectWhich: NewKeyboard(1<<0) | MapNotify(1<<1) | StateNotify(1<<2);
    // selectAll: NewKeyboard; affectMap/map: KeySyms | ModifierMap; affectState/stateDetails: ModifierState.
    // Subscribe before XkbGetState so transitions around startup buffer in order instead of being missed.
    uint16_t map_mask = (uint16_t)(X11_XKB_KEY_SYMS_MASK | X11_XKB_MOD_MAP_MASK);
    struct {
        uint8_t major, minor;
        uint16_t len, dev, affect_which, clear, select_all, affect_map, map, affect_state, state_details;
    } sel_req = {
        qr->major_opcode, 1u, 5u, 0x0100u, 7u, 0u, 1u, map_mask, map_mask,
        X11_XKB_STATE_MOD_MASK, X11_XKB_STATE_MOD_MASK
    };
    _Static_assert(sizeof(sel_req) == 20u, "XkbSelectEvents size");
    const xcb_protocol_request_t smeta = { .count = 1u, .ext = &xkb_ext, .opcode = 1u, .isvoid = 1u };
    struct iovec sp[3] = { { 0 }, { 0 }, { &sel_req, sizeof(sel_req) } };
    xcb_void_cookie_t sc = { xcb_send_request(s->xcb, XCB_REQUEST_CHECKED, &sp[2], &smeta) };
    xcb_generic_error_t *serr = xcb_request_check(s->xcb, sc);
    if (!serr && !xcb_connection_has_error(s->xcb) && qr->first_event >= 64u && qr->first_event < 128u) s->x11_xkb_ev = qr->first_event;
    free(serr);
    if (s->x11_xkb_ev == 0u) return;
    struct { uint8_t major, minor; uint16_t len, dev, pad; } st_req = { qr->major_opcode, 4u, 2u, 0x0100u, 0u };
    _Static_assert(sizeof(st_req) == 8u, "XkbGetState size");
    const xcb_protocol_request_t stmeta = { .count = 1u, .ext = &xkb_ext, .opcode = 4u, .isvoid = 0u };
    struct iovec stp[3] = { { 0 }, { 0 }, { &st_req, sizeof(st_req) } };
    xcb_generic_error_t *sterr = NULL;
    uint8_t *strep = (uint8_t *)xcb_wait_for_reply(s->xcb, xcb_send_request(s->xcb, XCB_REQUEST_CHECKED, &stp[2], &stmeta), &sterr);
    if (!sterr && strep && strep[0] == 1u) {
        s->x11_xkb_core_dev = strep[1];
        s->x11_xkb_raw_mods = strep[8];
    }
    free(strep);
    free(sterr);
}

static uint8_t x11_xkb_mod_bit(struct xkb_keymap *map, const char *name) {
    if (!map) return 0u;
    xkb_mod_index_t idx = xkb_keymap_mod_get_index(map, name);
    return (idx != XKB_MOD_INVALID && idx < 8u) ? (uint8_t)(1u << idx) : 0u;
}

static void x11_install_xkb_map(LinuxShell *s, struct xkb_keymap *map, struct xkb_state *nst) {
    compose_reset(s);
    if (s->xkb_st) xkb_state_unref(s->xkb_st);
    if (s->xkb_map) xkb_keymap_unref(s->xkb_map);
    s->xkb_map = map;
    s->xkb_st = nst;
    uint8_t m_num = x11_xkb_mod_bit(map, XKB_MOD_NAME_NUM);
    uint8_t m_l3 = 0u, m_l5 = 0u;
    bool has_base_caps = false, has_shifted_caps = false, has_num_lock = false;
    struct xkb_state *probe = xkb_state_new(map);
    xkb_keycode_t lo = xkb_keymap_min_keycode(map);
    xkb_keycode_t hi = xkb_keymap_max_keycode(map);
    if (hi > 255u) hi = 255u;
    if (lo <= hi) {
        for (xkb_keycode_t kc = lo; kc <= hi; kc++) {
            xkb_layout_index_t nl = xkb_keymap_num_layouts_for_key(map, kc);
            for (xkb_layout_index_t lay = 0u; lay < nl; lay++) {
                xkb_level_index_t nv = xkb_keymap_num_levels_for_key(map, kc, lay);
                for (xkb_level_index_t lvl = 0u; lvl < nv; lvl++) {
                    const xkb_keysym_t *ls = NULL;
                    if (xkb_keymap_key_get_syms_by_level(map, kc, lay, lvl, &ls) != 1 || !ls) continue;
                    xkb_keysym_t sym = ls[0];
                    if (lay == 0u && sym == XKB_KEY_Num_Lock) has_num_lock = true;
                    else if (sym == XKB_KEY_Caps_Lock) {
                        if (lay == 0u && lvl == 0u) has_base_caps = true;
                        else if (lvl >= 1u) has_shifted_caps = true;
                    } else if (lvl == 0u && probe && (sym == XKB_KEY_ISO_Level3_Shift || sym == XKB_KEY_ISO_Level5_Shift)) {
                        xkb_state_update_mask(probe, 0u, 0u, 0u, 0u, 0u, lay);
                        (void)xkb_state_update_key(probe, kc, XKB_KEY_DOWN);
                        uint8_t bits = (uint8_t)(xkb_state_serialize_mods(probe, XKB_STATE_MODS_EFFECTIVE) & 0xF8u);
                        (void)xkb_state_update_key(probe, kc, XKB_KEY_UP);
                        if (sym == XKB_KEY_ISO_Level3_Shift) m_l3 |= bits;
                        else m_l5 |= bits;
                    }
                }
            }
        }
    }
    if (probe) xkb_state_unref(probe);
    s->x11_xkb_mod_num = has_num_lock ? m_num : 0u;
    s->x11_xkb_mod_level3 = m_l3;
    s->x11_xkb_mod_level5 = m_l5;
    s->x11_xkb_shifted_caps_only = has_shifted_caps && !has_base_caps;
}

static void x11_load_xkb_keymap(LinuxShell *s, bool initial) {
    if (!s || !s->xkb_ctx) return;
    if (s->xcb && s->xroot != XCB_WINDOW_NONE && s->xkb_rules_names != XCB_ATOM_NONE) {
        xcb_get_property_reply_t *r = xcb_get_property_reply(
            s->xcb, xcb_get_property(s->xcb, 0, s->xroot, s->xkb_rules_names, XCB_ATOM_STRING, 0u, 256u), NULL);
        if (r) {
            int rlen = xcb_get_property_value_length(r);
            const char *val = (const char *)xcb_get_property_value(r);
            if (x11_prop_reply_valid(r->type, XCB_ATOM_STRING, r->format, r->bytes_after, rlen, val != NULL, r->length)) {
                size_t ulen = (size_t)rlen;
                bool same = !initial && s->x11_xkb_names && (size_t)s->x11_xkb_names_len == ulen
                    && memcmp(s->x11_xkb_names, val, ulen) == 0;
                if (!same) {
                    char scratch[1024];
                    const char *parts[5];
                    if (x11_parse_xkb_rules_names(val, ulen, scratch, sizeof(scratch), parts)) {
                        struct xkb_rule_names rn = {
                            .rules = parts[0], .model = parts[1], .layout = parts[2],
                            .variant = parts[3], .options = parts[4],
                        };
                        struct xkb_keymap *map = xkb_keymap_new_from_names(s->xkb_ctx, &rn, XKB_KEYMAP_COMPILE_NO_FLAGS);
                        struct xkb_state *nst = map ? xkb_state_new(map) : NULL;
                        if (map && nst) {
                            x11_install_xkb_map(s, map, nst);
                            char *copy = (char *)malloc(ulen);
                            free(s->x11_xkb_names);
                            if (copy) {
                                memcpy(copy, val, ulen);
                                s->x11_xkb_names = copy;
                                s->x11_xkb_names_len = (uint16_t)ulen;
                            } else {
                                s->x11_xkb_names = NULL;
                                s->x11_xkb_names_len = 0u;
                            }
                        } else if (map) {
                            xkb_keymap_unref(map);
                        }
                    }
                }
            }
            free(r);
        }
    }
    if (initial && !s->xkb_st) {
        struct xkb_keymap *map = xkb_keymap_new_from_names(s->xkb_ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (map) {
            struct xkb_state *nst = xkb_state_new(map);
            if (nst) {
                x11_install_xkb_map(s, map, nst);
            } else {
                xkb_keymap_unref(map);
            }
        }
    }
}

static void x11_keymap_refresh(LinuxShell *s, uint8_t req_first, uint8_t req_count, bool allow_full_retry) {
    uint8_t first = 0u, count = 0u, total = 0u;
    if (!s || !s->xcb || !x11_clamp_keycode_range(s->x11_min_kc, s->x11_max_kc, req_first, req_count, &first, &count, &total)) return;
    xcb_get_keyboard_mapping_reply_t *r = xcb_get_keyboard_mapping_reply(
        s->xcb, xcb_get_keyboard_mapping(s->xcb, first, count), NULL);
    if (!r) return;
    uint8_t per = r->keysyms_per_keycode;
    int slen = xcb_get_keyboard_mapping_keysyms_length(r);
    const xcb_keysym_t *syms = xcb_get_keyboard_mapping_keysyms(r);
    if (!x11_keymap_reply_valid(count, per, slen, syms != NULL, r->length)) {
        free(r);
        return;
    }
    if (!s->x11_syms || s->x11_syms_per_kc != per) {
        if (first != s->x11_min_kc || count != total) {
            free(r);
            if (allow_full_retry) x11_keymap_refresh(s, s->x11_min_kc, total, false);
            return;
        }
        xcb_keysym_t *next = (xcb_keysym_t *)calloc((size_t)total * (size_t)per, sizeof(xcb_keysym_t));
        if (!next) { free(r); return; }
        free(s->x11_syms);
        s->x11_syms = next;
        s->x11_syms_per_kc = per;
    }
    memcpy(s->x11_syms + (size_t)(first - s->x11_min_kc) * (size_t)per,
           syms, (size_t)count * (size_t)per * sizeof(xcb_keysym_t));
    free(r);
}

static xkb_keysym_t x11_row_base_sym(const xcb_keysym_t *row, uint8_t per) {
    if (row[0] != 0u) return row[0];
    return per > 1u ? row[1] : 0u;
}

static void x11_keymap_refresh_mods(LinuxShell *s) {
    if (!s) return;
    if (!s->xcb || !s->x11_syms || s->x11_syms_per_kc == 0u) {
        s->x11_mods_valid = false;
        s->x11_mods_dirty = false;
        s->x11_mod_num_lock = 0u;
        s->x11_mod_mode_switch = 0u;
        s->x11_mod_level3 = 0u;
        s->x11_mod_level5 = 0u;
        s->x11_mod_preserve = (uint8_t)(XCB_MOD_MASK_SHIFT | XCB_MOD_MASK_LOCK | XCB_MOD_MASK_CONTROL);
        s->x11_lock_mode = X11_LOCK_CAPS;
        s->x11_lock_map_empty = false;
        memset(s->x11_mod_kc_bits, 0, sizeof(s->x11_mod_kc_bits));
        return;
    }
    xcb_get_modifier_mapping_reply_t *mr = xcb_get_modifier_mapping_reply(
        s->xcb, xcb_get_modifier_mapping(s->xcb), NULL);
    if (!mr) { s->x11_mods_dirty = true; return; }
    uint8_t kpm = mr->keycodes_per_modifier;
    const xcb_keycode_t *kcs = xcb_get_modifier_mapping_keycodes(mr);
    int klen = xcb_get_modifier_mapping_keycodes_length(mr);
    if (!x11_modmap_reply_valid(kpm, klen, kcs != NULL, mr->length)) {
        s->x11_mods_dirty = true;
        free(mr);
        return;
    }
    uint8_t num_mask = 0u, mode_mask = 0u, lvl3_mask = 0u, lvl5_mask = 0u;
    uint8_t preserve = (uint8_t)(XCB_MOD_MASK_SHIFT | XCB_MOD_MASK_LOCK | XCB_MOD_MASK_CONTROL);
    uint8_t lock_mode = X11_LOCK_NONE;
    bool lock_has_kc = false;
    uint64_t mod_bits[4] = { 0uLL, 0uLL, 0uLL, 0uLL };
    if (kpm > 0u) {
        // Inspect Lock (mod=1) and Mod1..Mod5 (mod=3..7) using only Group 0's base symbol so
        // later-group symbols (e.g. `<RALT>` holding `ISO_Level3_Shift` in Group 2 of `us,de`)
        // cannot claim a keycode's global core modifier bit.
        for (uint32_t mod = 1u; mod < 8u; mod++) {
            if (mod == 2u) continue;
            uint8_t bit = (uint8_t)(1u << mod);
            for (uint32_t slot = 0u; slot < (uint32_t)kpm; slot++) {
                xcb_keycode_t kc = kcs[mod * (uint32_t)kpm + slot];
                if (kc < s->x11_min_kc || kc > s->x11_max_kc) continue;
                mod_bits[(uint32_t)kc >> 6u] |= 1uLL << ((uint32_t)kc & 63u);
                const xcb_keysym_t *row = s->x11_syms + (size_t)(kc - s->x11_min_kc) * (size_t)s->x11_syms_per_kc;
                if (mod == 1u) {
                    lock_has_kc = true;
                    uint32_t g0_cols = s->x11_syms_per_kc > 1u ? 2u : 1u;
                    for (uint32_t gcol = 0u; gcol < g0_cols; gcol++) {
                        xkb_keysym_t lsym = row[gcol];
                        if (lsym == XKB_KEY_Caps_Lock) lock_mode = X11_LOCK_CAPS;
                        else if (lsym == XKB_KEY_Shift_Lock && lock_mode == X11_LOCK_NONE) lock_mode = X11_LOCK_SHIFT;
                    }
                } else {
                    xkb_keysym_t sym = x11_row_base_sym(row, s->x11_syms_per_kc);
                    if (sym == XKB_KEY_Num_Lock) num_mask |= bit;
                    else if (sym == XKB_KEY_Mode_switch) mode_mask |= bit;
                    else if (sym == XKB_KEY_ISO_Level3_Shift) lvl3_mask |= bit;
                    else if (sym == XKB_KEY_ISO_Level5_Shift) lvl5_mask |= bit;
                    else if (sym == XKB_KEY_Alt_L || sym == XKB_KEY_Alt_R
                             || sym == XKB_KEY_Meta_L || sym == XKB_KEY_Meta_R
                             || sym == XKB_KEY_Super_L || sym == XKB_KEY_Super_R
                             || sym == XKB_KEY_Hyper_L || sym == XKB_KEY_Hyper_R) {
                        preserve |= bit;
                    }
                }
            }
        }
    }
    free(mr);
    s->x11_mods_valid = true;
    s->x11_mods_dirty = false;
    s->x11_mod_num_lock = num_mask;
    s->x11_mod_mode_switch = mode_mask;
    s->x11_mod_level3 = lvl3_mask;
    s->x11_mod_level5 = lvl5_mask;
    s->x11_mod_preserve = preserve;
    s->x11_lock_mode = lock_mode;
    s->x11_lock_map_empty = !lock_has_kc;
    memcpy(s->x11_mod_kc_bits, mod_bits, sizeof(s->x11_mod_kc_bits));
}

static bool x11_handle_keysym_change(LinuxShell *s, uint8_t first, uint8_t count) {
    if (!s || s->no_key || count == 0u) return false;
    bool was_empty = (s->x11_syms == NULL);
    x11_keymap_refresh(s, first, count, true);
    bool touches_mod = was_empty || !s->x11_mods_valid || s->x11_mods_dirty || count > 1u
        || (s->x11_mod_kc_bits[(uint32_t)first >> 6u] & (1uLL << ((uint32_t)first & 63u))) != 0uLL;
    if (touches_mod) x11_keymap_refresh_mods(s);
    if (count > 1u && s->xkb_ctx) x11_load_xkb_keymap(s, false);
    return touches_mod;
}

static bool x11_xkb_layout_base(
    struct xkb_keymap *map, xkb_keycode_t kc, xkb_layout_index_t lay,
    xkb_keysym_t *l0_out, xkb_keysym_t *l1_out, bool *one_level_out
) {
    *one_level_out = xkb_keymap_num_levels_for_key(map, kc, lay) <= 1u;
    const xkb_keysym_t *ls = NULL;
    int n0 = xkb_keymap_key_get_syms_by_level(map, kc, lay, 0u, &ls);
    if (n0 == 1 && ls) *l0_out = ls[0];
    ls = NULL;
    int n1 = xkb_keymap_key_get_syms_by_level(map, kc, lay, 1u, &ls);
    if (n1 == 1 && ls) *l1_out = ls[0];
    return (n0 == 0 || n0 == 1) && (n1 == 0 || n1 == 1);
}

static xkb_keysym_t x11_lookup_core_keysym(const LinuxShell *s, xcb_keycode_t detail, uint16_t state, xkb_keysym_t xkb_sym, bool *override_out) {
    if (override_out) *override_out = false;
    if (!s || !s->x11_syms || s->x11_syms_per_kc == 0u || detail < s->x11_min_kc || detail > s->x11_max_kc) {
        return XKB_KEY_NoSymbol;
    }
    xkb_keysym_t xkb_l0 = XKB_KEY_NoSymbol, xkb_l1 = XKB_KEY_NoSymbol;
    xkb_keysym_t g0_l0 = XKB_KEY_NoSymbol, g0_l1 = XKB_KEY_NoSymbol;
    bool has_xkb_lay = false, has_xkb_base = false, xkb_one_level = false;
    bool has_g0 = false, g0_one_level = false;
    uint8_t lvl3_mask = 0u;
    if (s->xkb_map && s->xkb_st) {
        xkb_layout_index_t lay = xkb_state_key_get_layout(s->xkb_st, detail);
        has_xkb_lay = (lay != XKB_LAYOUT_INVALID);
        if (has_xkb_lay) {
            has_xkb_base = x11_xkb_layout_base(s->xkb_map, detail, lay, &xkb_l0, &xkb_l1, &xkb_one_level);
            xkb_level_index_t lvl = xkb_state_key_get_level(s->xkb_st, detail, lay);
            if (lvl != XKB_LEVEL_INVALID && lvl >= 2u) {
                lvl3_mask = (uint8_t)(s->x11_mod_level3 | s->x11_mod_level5);
            }
        }
        if (lay == 0u) {
            has_g0 = has_xkb_base;
            g0_one_level = xkb_one_level;
            g0_l0 = xkb_l0;
            g0_l1 = xkb_l1;
        } else if (xkb_keymap_num_layouts_for_key(s->xkb_map, detail) > 0u) {
            has_g0 = x11_xkb_layout_base(s->xkb_map, detail, 0u, &g0_l0, &g0_l1, &g0_one_level);
        }
    }
    uint8_t eff_num = s->x11_mods_valid
        ? x11_prefer_unpreserved(s->x11_mod_num_lock, s->x11_xkb_mod_num, s->x11_mod_preserve)
        : s->x11_mod_num_lock;
    uint8_t lock_mode = x11_effective_lock_mode(s->x11_mods_valid, s->x11_lock_mode, s->x11_has_xkb, s->x11_lock_map_empty, s->x11_xkb_shifted_caps_only);
    const xcb_keysym_t *row = s->x11_syms + (size_t)(detail - s->x11_min_kc) * (size_t)s->x11_syms_per_kc;
    return x11_core_keysym_pick(row, s->x11_syms_per_kc, state,
                                eff_num, s->x11_mod_mode_switch, lock_mode,
                                s->x11_has_xkb, xkb_sym,
                                has_xkb_lay, has_xkb_base, xkb_l0, xkb_l1, xkb_one_level,
                                has_g0, g0_l0, g0_l1, g0_one_level, lvl3_mask,
                                xkb_keysym_to_lower, xkb_keysym_to_upper, override_out);
}

#define X11_RESOURCE_MANAGER_MAX (256u * 1024u)

static inline uint16_t x11_window_dim_px(uint32_t pt, float eff_scale, uint16_t min_px) {
    float es = (isfinite(eff_scale) && eff_scale > 0.0f) ? eff_scale : 1.0f;
    float px = roundf((float)pt * es);
    if (!isfinite(px) || px >= 65535.0f) return 65535u;
    if (px <= (float)min_px) return min_px;
    return (uint16_t)px;
}

// Locale-independent positive decimal parser (no NUL termination required).
static inline bool x11_parse_dpi_value(const char *s, size_t len, double *out) {
    size_t i = 0u;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    double val = 0.0;
    size_t int_digits = 0u;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        if (val < 1e6) val = val * 10.0 + (double)(s[i] - '0');
        int_digits++;
        i++;
    }
    size_t frac_digits = 0u;
    if (i < len && s[i] == '.') {
        i++;
        double place = 0.1;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            if (place > 1e-9) {
                val += (double)(s[i] - '0') * place;
                place *= 0.1;
            }
            frac_digits++;
            i++;
        }
    }
    if (int_digits == 0u && frac_digits == 0u) return false;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i != len || !isfinite(val) || val <= 0.0) return false;
    *out = val;
    return true;
}

static inline float x11_clamp_display_scale(double raw) {
    if (!isfinite(raw) || raw < 1.0) return 1.0f;
    if (raw > 4.0) return 4.0f;
    return (float)raw;
}

// Fallback display scale from GDK_SCALE then QT_SCALE_FACTOR when Xft.dpi is absent or invalid.
static inline float x11_env_display_scale(const char *gdk_scale, const char *qt_scale) {
    const char *cands[2] = { gdk_scale, qt_scale };
    for (size_t i = 0u; i < 2u; i++) {
        const char *v = cands[i];
        if (!v || !v[0]) continue;
        double parsed = 0.0;
        if (x11_parse_dpi_value(v, strlen(v), &parsed)) {
            return x11_clamp_display_scale(parsed);
        }
    }
    return 1.0f;
}

// Reads `Xft.dpi` from an X11 RESOURCE_MANAGER STRING property and maps it to [1.0, 4.0],
// matching Wayland's display scale bounds. The last `Xft.dpi` entry wins; absent or invalid
// entries return `fallback` (clamped to [1.0, 4.0]).
static inline float x11_parse_xft_dpi_scale(const char *data, size_t len, float fallback) {
    float fb = x11_clamp_display_scale((double)fallback);
    if (!data || len == 0u) return fb;
    while (len > 0u && data[len - 1u] == '\0') len--;
    if (len == 0u || memchr(data, '\0', len) != NULL) return fb;
    static const char key[] = "Xft.dpi";
    const size_t key_len = sizeof(key) - 1u;
    float scale = fb;
    bool continued = false;
    size_t pos = 0u;
    while (pos < len) {
        size_t line_start = pos;
        while (pos < len && data[pos] != '\n') pos++;
        size_t line_end = pos;
        if (pos < len && data[pos] == '\n') pos++;
        size_t trim = line_end;
        if (trim > line_start && data[trim - 1u] == '\r') trim--;
        size_t bs = 0u;
        while (bs < trim - line_start && data[trim - 1u - bs] == '\\') bs++;
        bool next_continued = (bs & 1u) != 0u;
        if (!continued) {
            size_t i = line_start;
            while (i < trim && (data[i] == ' ' || data[i] == '\t')) i++;
            if (i < trim && data[i] == '!') {
                // Xrm comment lines do not continue across trailing backslashes.
                next_continued = false;
            } else if (trim - i > key_len && memcmp(data + i, key, key_len) == 0) {
                i += key_len;
                while (i < trim && (data[i] == ' ' || data[i] == '\t')) i++;
                if (i < trim && data[i] == ':') {
                    double dpi = 0.0;
                    const char *val = data + i + 1u;
                    size_t vlen = trim - (i + 1u);
                    if (!next_continued && x11_parse_dpi_value(val, vlen, &dpi)) {
                        scale = x11_clamp_display_scale(dpi / 96.0);
                    } else {
                        scale = fb;
                    }
                }
            }
        }
        continued = next_continued;
    }
    return scale;
}

static float x11_read_display_scale(xcb_connection_t *xcb, xcb_window_t root, float fallback) {
    float fb = x11_clamp_display_scale((double)fallback);
    if (!xcb || root == XCB_WINDOW_NONE) return fb;
    xcb_get_property_reply_t *r = xcb_get_property_reply(
        xcb, xcb_get_property(xcb, 0, root, XCB_ATOM_RESOURCE_MANAGER, XCB_ATOM_STRING,
                              0u, X11_RESOURCE_MANAGER_MAX / 4u),
        NULL);
    if (!r) return fb;
    float scale = fb;
    if (r->type == XCB_ATOM_STRING && r->format == 8u && r->bytes_after == 0u) {
        int rlen = xcb_get_property_value_length(r);
        const char *val = (const char *)xcb_get_property_value(r);
        if (val && rlen > 0 && (uint64_t)rlen <= (uint64_t)r->length * 4uLL) {
            scale = x11_parse_xft_dpi_scale(val, (size_t)rlen, fb);
        }
    }
    free(r);
    return scale;
}

static xcb_visualid_t x11_argb_visual(xcb_screen_t *screen) {
    for (xcb_depth_iterator_t d = xcb_screen_allowed_depths_iterator(screen); d.rem; xcb_depth_next(&d)) {
        if (d.data->depth != 32) continue;
        for (xcb_visualtype_iterator_t v = xcb_depth_visuals_iterator(d.data); v.rem; xcb_visualtype_next(&v)) {
            if (v.data->_class == XCB_VISUAL_CLASS_TRUE_COLOR && v.data->red_mask == 0xff0000 &&
                v.data->green_mask == 0xff00 && v.data->blue_mask == 0xff) return v.data->visual_id;
        }
    }
    return XCB_NONE;
}

static bool x11_create_window(LinuxShell *s, xcb_screen_t *scr, uint32_t events, bool override_redirect, xcb_visualid_t argb) {
    uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
    xcb_create_window_value_list_t attrs = {
        .background_pixel = argb ? 0 : scr->black_pixel,
        .border_pixel = 0,
        .override_redirect = override_redirect,
        .event_mask = events,
    };
    if (override_redirect) mask |= XCB_CW_OVERRIDE_REDIRECT;
    if (argb) {
        // A different depth can't inherit the root's border pixmap or colormap.
        mask |= XCB_CW_BORDER_PIXEL | XCB_CW_COLORMAP;
        attrs.colormap = xcb_generate_id(s->xcb);
        xcb_generic_error_t *err = xcb_request_check(s->xcb, xcb_create_colormap_checked(
            s->xcb, XCB_COLORMAP_ALLOC_NONE, attrs.colormap, scr->root, argb));
        if (err) { free(err); return false; }
    }
    float es = effective_scale(s);
    uint16_t pw = x11_window_dim_px(s->w_pt, es, 1u);
    uint16_t ph = x11_window_dim_px(s->h_pt, es, 1u);
    xcb_window_t win = xcb_generate_id(s->xcb);
    xcb_generic_error_t *err = xcb_request_check(s->xcb, xcb_create_window_aux_checked(
        s->xcb, argb ? 32 : XCB_COPY_FROM_PARENT, win, scr->root, 0, 0, pw, ph,
        0, XCB_WINDOW_CLASS_INPUT_OUTPUT, argb ? argb : scr->root_visual, mask, &attrs));
    if (err || xcb_connection_has_error(s->xcb)) {
        free(err);
        if (attrs.colormap) xcb_free_colormap(s->xcb, attrs.colormap);
        return false;
    }
    s->xwin = win;
    s->x11_w_px = pw;
    s->x11_h_px = ph;
    s->x11_argb_colormap = attrs.colormap;
    return true;
}

enum { X11_ABOVE_DEFAULT = 0u, X11_ABOVE_OFF = 1u, X11_ABOVE_ON = 2u };
enum { X11_WITHDRAW_IDLE = 0u, X11_WITHDRAW_PENDING = 1u, X11_WITHDRAW_SHOW_PENDING = 2u };
#define X11_WITHDRAW_TIMEOUT_NS 250000000uLL
#define X11_NET_WM_STATE_MAX_ATOMS 256u

static bool x11_seq_at_least(uint32_t seq, uint32_t since) {
    return ((uint32_t)(seq - since) & 0x80000000u) == 0u;
}

static void x11_send_net_wm_state(LinuxShell *s, uint32_t action, xcb_atom_t atom) {
    if (s->xroot == XCB_WINDOW_NONE) return;
    xcb_client_message_event_t cm;
    memset(&cm, 0, sizeof(cm));
    cm.response_type = XCB_CLIENT_MESSAGE;
    cm.format = 32u;
    cm.window = s->xwin;
    cm.type = s->net_state;
    cm.data.data32[0] = action;
    cm.data.data32[1] = atom;
    cm.data.data32[3] = 1u;
    xcb_send_event(s->xcb, 0, s->xroot,
                   XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                   (const char *)&cm);
}

static bool x11_want_above(const LinuxShell *s) {
    if (s->x11_above_mode == X11_ABOVE_ON) return true;
    if (s->x11_above_mode == X11_ABOVE_OFF) return false;
    return s->no_key || s->is_overlay || s->is_panel;
}

static uint32_t x11_write_wm_state_prop(LinuxShell *s, xcb_atom_t states[3]) {
    if (s->net_state == XCB_ATOM_NONE) return 0u;
    uint32_t sn = 0u;
    if (x11_want_above(s) && s->net_above != XCB_ATOM_NONE) states[sn++] = s->net_above;
    if ((s->no_key || s->is_overlay || s->is_panel) && s->net_sticky != XCB_ATOM_NONE) {
        states[sn++] = s->net_sticky;
    }
    if (s->fullscreen && s->net_full != XCB_ATOM_NONE) states[sn++] = s->net_full;
    if (sn > 0u) {
        xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin,
                            s->net_state, XCB_ATOM_ATOM, 32u, sn, states);
    } else {
        xcb_delete_property(s->xcb, s->xwin, s->net_state);
    }
    return sn;
}

static void x11_map_with_state(LinuxShell *s) {
    xcb_atom_t states[3];
    uint32_t sn = x11_write_wm_state_prop(s, states);
    xcb_void_cookie_t mc = xcb_map_window(s->xcb, s->xwin);
    s->x11_map_seq = (uint32_t)mc.sequence;
    // Follow the map with one idempotent _NET_WM_STATE_ADD (1) message per atom for managed
    // windows (covers timeout fallback or WMs applying EWMH state via client messages).
    if (!(s->no_key || s->is_overlay)) {
        for (uint32_t i = 0u; i < sn; i++) x11_send_net_wm_state(s, 1u, states[i]);
    }
    xcb_flush(s->xcb);
}

static bool x11_can_sync_wm_state(const LinuxShell *s) {
    return !s->dead && ui_shell_core_is_visible(&s->core)
        && s->x11_withdraw_state == X11_WITHDRAW_IDLE;
}

static void x11_observe_fullscreen(LinuxShell *s, bool full) {
    // Only a change is news: a notification sent before a fullscreen request repeats the old
    // state, matching Wayland's acked_full.
    if (s->x11_acked_full != full) {
        s->x11_acked_full = full;
        s->fullscreen = full;
    }
}

static void x11_sync_net_wm_state(LinuxShell *s) {
    if (!s->xcb || !s->xwin || s->net_state == XCB_ATOM_NONE || s->net_full == XCB_ATOM_NONE) {
        return;
    }
    xcb_get_property_reply_t *r = xcb_get_property_reply(
        s->xcb, xcb_get_property(s->xcb, 0, s->xwin, s->net_state,
                                 XCB_ATOM_ATOM, 0u, X11_NET_WM_STATE_MAX_ATOMS), NULL);
    if (!r) {
        if (xcb_connection_has_error(s->xcb)) shell_die(s);
        return;
    }
    if (r->type == XCB_ATOM_NONE) {
        free(r);
        x11_observe_fullscreen(s, false);
        return;
    }
    if (r->type == XCB_ATOM_ATOM && r->format == 32u
        && r->value_len <= r->length && r->value_len <= X11_NET_WM_STATE_MAX_ATOMS) {
        const uint8_t *raw = (const uint8_t *)xcb_get_property_value(r);
        if (r->value_len == 0u || raw) {
            bool found = false;
            for (uint32_t i = 0u; i < r->value_len; i++) {
                xcb_atom_t atom = XCB_ATOM_NONE;
                memcpy(&atom, raw + (size_t)i * sizeof(atom), sizeof(atom));
                if (atom == s->net_full) {
                    found = true;
                    break;
                }
            }
            if (found || r->bytes_after == 0u) x11_observe_fullscreen(s, found);
        }
    }
    free(r);
}

static bool x11_wm_state_withdrawn(LinuxShell *s) {
    xcb_get_property_reply_t *r = xcb_get_property_reply(
        s->xcb, xcb_get_property(s->xcb, 0, s->xwin, s->wm_state,
                                 XCB_GET_PROPERTY_TYPE_ANY, 0u, 2u), NULL);
    if (!r) {
        if (xcb_connection_has_error(s->xcb)) {
            s->x11_withdraw_state = X11_WITHDRAW_IDLE;
            s->x11_withdraw_deadline_ns = 0uLL;
            shell_die(s);
        }
        return false;
    }
    bool done = (r->type == XCB_ATOM_NONE);
    if (!done && r->type == s->wm_state && r->format == 32u
        && r->length >= 1u && r->value_len >= 1u) {
        const void *val = xcb_get_property_value(r);
        if (val) {
            uint32_t st = 0u;
            memcpy(&st, val, sizeof(st));
            done = (st == 0u); // ICCCM 4.1.3.1 WithdrawnState
        }
    }
    free(r);
    return done;
}

static void x11_finish_withdraw(LinuxShell *s) {
    bool want_show = (s->x11_withdraw_state == X11_WITHDRAW_SHOW_PENDING);
    s->x11_withdraw_state = X11_WITHDRAW_IDLE;
    s->x11_withdraw_deadline_ns = 0uLL;
    if (want_show && !s->dead && s->xcb && s->xwin && ui_shell_core_is_visible(&s->core)) {
        x11_map_with_state(s);
    }
}

UI_LINUX_INTERNAL bool open_x11(LinuxShell *s) {
    int screen_num = 0;
    s->xcb = xcb_connect(NULL, &screen_num);
    if (!s->xcb || xcb_connection_has_error(s->xcb)) return false;
    s->scale = 1.0f;
    const xcb_setup_t *setup = xcb_get_setup(s->xcb);
    if (!setup) return false;
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(setup);
    xcb_window_t root0 = (it.rem && it.data) ? it.data->root : XCB_WINDOW_NONE;
    for (int i = 0; i < screen_num && it.rem; i++) xcb_screen_next(&it);
    xcb_screen_t *scr = it.data;
    if (!scr) return false;
    s->xroot = scr->root;
    s->xroot0 = root0;
    s->x11_env_scale = x11_env_display_scale(getenv("GDK_SCALE"), getenv("QT_SCALE_FACTOR"));
    if (root0 != XCB_WINDOW_NONE) {
        // Subscribe before reading RESOURCE_MANAGER so a concurrent xrdb update is not missed;
        // also covers no_key panels/overlays and screens where s->xroot != root0.
        uint32_t root_mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
        xcb_change_window_attributes(s->xcb, root0, XCB_CW_EVENT_MASK, &root_mask);
    }
    s->scale = x11_read_display_scale(s->xcb, root0, s->x11_env_scale);
    s->xscr_w = scr->width_in_pixels;
    s->xscr_h = scr->height_in_pixels;
    s->x11_min_kc = setup->min_keycode;
    s->x11_max_kc = setup->max_keycode;
    x11_init_xkb_ext(s);
    s->xkb_rules_names = intern(s->xcb, "_XKB_RULES_NAMES");
    if (!s->no_key && s->xkb_rules_names != XCB_ATOM_NONE && s->xroot != s->xroot0) {
        // Per-client mask: `setxkbmap` writes `_XKB_RULES_NAMES` after map notification fires.
        uint32_t root_mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
        xcb_change_window_attributes(s->xcb, s->xroot, XCB_CW_EVENT_MASK, &root_mask);
    }
    if (s->xkb_ctx) x11_load_xkb_keymap(s, true);
    if (!s->no_key && s->x11_min_kc >= 8u && s->x11_max_kc >= s->x11_min_kc) {
        x11_keymap_refresh(s, s->x11_min_kc, (uint8_t)(s->x11_max_kc - s->x11_min_kc + 1u), false);
        x11_keymap_refresh_mods(s);
    }
    uint32_t ev_mask = XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_PROPERTY_CHANGE;
    if (!s->no_key) ev_mask |= XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE | XCB_EVENT_MASK_FOCUS_CHANGE;
    if (!s->ignores_mouse) {
        ev_mask |= XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE
                 | XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_LEAVE_WINDOW;
    }
    bool override_redirect = s->no_key || s->is_overlay;
    xcb_visualid_t argb = s->is_panel ? x11_argb_visual(scr) : XCB_NONE;
    bool created = argb && x11_create_window(s, scr, ev_mask, override_redirect, argb);
    if (!created && !x11_create_window(s, scr, ev_mask, override_redirect, XCB_NONE)) return false;
    uint32_t tlen = (uint32_t)strlen(s->title);
    xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, tlen, s->title);
    xcb_atom_t net_wm_name = intern(s->xcb, "_NET_WM_NAME");
    xcb_atom_t utf8_str = intern(s->xcb, "UTF8_STRING");
    if (net_wm_name != XCB_ATOM_NONE && utf8_str != XCB_ATOM_NONE) {
        xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, net_wm_name, utf8_str, 8, tlen, s->title);
    }
    s->wm_protocols = intern(s->xcb, "WM_PROTOCOLS");
    s->wm_delete = intern(s->xcb, "WM_DELETE_WINDOW");
    s->net_state = intern(s->xcb, "_NET_WM_STATE");
    s->net_full = intern(s->xcb, "_NET_WM_STATE_FULLSCREEN");
    s->net_above = intern(s->xcb, "_NET_WM_STATE_ABOVE");
    s->net_workarea = intern(s->xcb, "_NET_WORKAREA");
    s->wm_state = intern(s->xcb, "WM_STATE");
    X11ClipState *cs = x11_clip_acquire(s);
    if (cs) {
        xcb_atom_t clip_atom = intern(s->xcb, "CLIPBOARD");
        pthread_mutex_lock(&g_x11_clip_mu);
        cs->atom_clipboard = clip_atom;
        pthread_mutex_unlock(&g_x11_clip_mu);
        cs->atom_targets = intern(s->xcb, "TARGETS");
        cs->atom_utf8 = utf8_str;
        cs->atom_text_plain_utf8 = intern(s->xcb, "text/plain;charset=utf-8");
        cs->atom_text_plain = intern(s->xcb, "text/plain");
        cs->atom_uri_list = intern(s->xcb, FILES_LIST);
        cs->atom_files_gnome = intern(s->xcb, FILES_GNOME);
        cs->atom_files_kde = intern(s->xcb, FILES_KDE_CUT);
        cs->atom_prop = intern(s->xcb, "BLOOD_UI_CLIPBOARD");
        cs->atom_incr = intern(s->xcb, "INCR");
        cs->atom_xdnd_selection = intern(s->xcb, "XdndSelection");
        cs->atom_xdnd_aware = intern(s->xcb, "XdndAware");
        cs->atom_xdnd_enter = intern(s->xcb, "XdndEnter");
        cs->atom_xdnd_position = intern(s->xcb, "XdndPosition");
        cs->atom_xdnd_status = intern(s->xcb, "XdndStatus");
        cs->atom_xdnd_leave = intern(s->xcb, "XdndLeave");
        cs->atom_xdnd_drop = intern(s->xcb, "XdndDrop");
        cs->atom_xdnd_finished = intern(s->xcb, "XdndFinished");
        cs->atom_xdnd_type_list = intern(s->xcb, "XdndTypeList");
        cs->atom_xdnd_proxy = intern(s->xcb, "XdndProxy");
        cs->atom_xdnd_action_copy = intern(s->xcb, "XdndActionCopy");
        cs->atom_xdnd_action_move = intern(s->xcb, "XdndActionMove");
        // XDND version 5 says other programs may drop their files here.
        uint32_t xdnd_ver = 5u;
        if (cs->atom_xdnd_aware != XCB_ATOM_NONE) {
            xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin,
                                cs->atom_xdnd_aware, XCB_ATOM_ATOM, 32u, 1u, &xdnd_ver);
        }
    }
    if (s->wm_protocols != XCB_ATOM_NONE && s->wm_delete != XCB_ATOM_NONE) {
        xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, s->wm_protocols, XCB_ATOM_ATOM, 32, 1, &s->wm_delete);
    }
    if (override_redirect || s->is_panel) {
        const char *type_name = override_redirect ? "_NET_WM_WINDOW_TYPE_NOTIFICATION"
                              : (!s->activating ? "_NET_WM_WINDOW_TYPE_UTILITY" : NULL);
        if (type_name) {
            xcb_atom_t wm_type = intern(s->xcb, "_NET_WM_WINDOW_TYPE");
            xcb_atom_t kind_atom = intern(s->xcb, type_name);
            if (wm_type != XCB_ATOM_NONE && kind_atom != XCB_ATOM_NONE) {
                xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, wm_type, XCB_ATOM_ATOM, 32, 1, &kind_atom);
            }
        }
        s->net_sticky = intern(s->xcb, "_NET_WM_STATE_STICKY");
        xcb_atom_t states[3];
        (void)x11_write_wm_state_prop(s, states);
    }
    x11_set_identity(s);
    if (ui_shell_core_is_visible(&s->core)) {
        xcb_void_cookie_t mc = xcb_map_window(s->xcb, s->xwin);
        s->x11_map_seq = (uint32_t)mc.sequence;
    }
    xcb_flush(s->xcb);
    UiSurface sd = { .kind = UI_SURFACE_XCB, .display = s->xcb, .xcb_window = s->xwin };
    s->gpu = ui_gpu_create(&sd, s->w_pt, s->h_pt, s->scale);
    s->kind = UI_SURFACE_XCB;
    return s->gpu != NULL;
}

static void x11_refresh_display_scale(LinuxShell *s) {
    if (!s || !s->xcb || s->xroot0 == XCB_WINDOW_NONE || xcb_connection_has_error(s->xcb)) return;
    float next = x11_read_display_scale(s->xcb, s->xroot0, s->x11_env_scale);
    if (xcb_connection_has_error(s->xcb) || fabsf(next - s->scale) < 0.0005f) return;
    s->scale = next;
    sync_x11_min_size(s);
    bool resized = false;
    if (s->x11_acked_full || s->fullscreen) {
        uint32_t nw = 0u, nh = 0u;
        if (x11_configure_size_pt(s->x11_w_px, s->x11_h_px, effective_scale(s), &nw, &nh)) {
            uint32_t old_w = s->w_pt, old_h = s->h_pt;
            set_size(s, nw, nh);
            resized = (s->w_pt != old_w || s->h_pt != old_h);
        }
    } else {
        configure_x11_window_size(s);
    }
    if (!resized) resize_gpu_for_shell(s);
    ui_linux_request_repaint(s);
}

// Keys and pointers carry the same core state. Only the low byte holds modifiers.
static uint8_t x11_state_mods(const LinuxShell *s, uint16_t state) {
    uint8_t mods = (uint8_t)(state & 0xFFu);
    if (!s->x11_mods_valid || !s->xkb_map) return mods;
    const uint8_t live[3] = { s->x11_mod_num_lock, s->x11_mod_level3, s->x11_mod_level5 };
    const uint8_t xkb[3] = { s->x11_xkb_mod_num, s->x11_xkb_mod_level3, s->x11_xkb_mod_level5 };
    uint8_t lock = x11_effective_lock_mode(s->x11_mods_valid, s->x11_lock_mode, s->x11_has_xkb,
                                           s->x11_lock_map_empty, s->x11_xkb_shifted_caps_only);
    return x11_translate_xkb_mods(mods, live, xkb, s->x11_mod_preserve, lock);
}

// Use the event's snapshot without changing the keyboard state on every motion.
static uint32_t x11_pointer_mods(const LinuxShell *s, uint16_t state) {
    uint8_t mods = x11_state_mods(s, state);
    return ((mods & XCB_MOD_MASK_CONTROL) ? MOD_PRIMARY : 0u)
         | ((mods & XCB_MOD_MASK_SHIFT) ? MOD_SHIFT : 0u)
         | ((mods & XCB_MOD_MASK_1) ? MOD_ALT : 0u)
         | ((mods & XCB_MOD_MASK_4) ? MOD_SUPER : 0u);
}

static void x11_emit_mods(LinuxShell *s, uint32_t mods) {
    if (mods == s->x11_last_mods) return;
    s->x11_last_mods = mods;
    ui_linux_push(s, (HostEvent){ .kind = EV_MODS, .mods = mods, .t_ns = mono_ns() });
}

static inline bool x11_button_code(uint8_t detail, uint32_t *out) {
    switch (detail) {
        case 1u: *out = UI_BUTTON_LEFT; return true;
        case 3u: *out = UI_BUTTON_RIGHT; return true;
        case 2u: *out = UI_BUTTON_MIDDLE; return true;
        default: return false;
    }
}

// The pointer is grabbed for the root while files are dragged: its points are made this window's.
static void x11_own_point(LinuxShell *s, xcb_window_t event, int16_t *x, int16_t *y) {
    if (event == s->xwin) return;
    xcb_translate_coordinates_reply_t *tr = xcb_translate_coordinates_reply(
        s->xcb, xcb_translate_coordinates(s->xcb, event, s->xwin, *x, *y), NULL);
    if (tr) { *x = tr->dst_x; *y = tr->dst_y; }
    free(tr);
}

UI_LINUX_INTERNAL void pump_x11(LinuxShell *s) {
    X11ClipState *cs = x11_clip_find(s);
    X11DndLook was = x11_dnd_look(cs);
    xcb_generic_event_t *ev;
    bool exposed = false;
    bool scale_dirty = false;
    while ((ev = xcb_poll_for_event(s->xcb)) != NULL) {
        uint8_t type = ev->response_type & 0x7Fu;
        bool synthetic = (ev->response_type & 0x80u) != 0u;
        if (type == XCB_CLIENT_MESSAGE) {
            const xcb_client_message_event_t *cm = (const xcb_client_message_event_t *)ev;
            if (s->wm_protocols != XCB_ATOM_NONE && s->wm_delete != XCB_ATOM_NONE
                && cm->type == s->wm_protocols && cm->data.data32[0] == s->wm_delete) {
                ui_linux_push(s, (HostEvent){ .kind = EV_QUIT, .t_ns = mono_ns() });
            } else if (cs && cm->type == cs->atom_xdnd_enter) {
                x11_dnd_enter(s, cs, cm);
            } else if (cs && cm->type == cs->atom_xdnd_position) {
                x11_dnd_position(s, cs, cm);
            } else if (cs && cm->type == cs->atom_xdnd_status) {
                x11_dnd_status(s, cs, cm);
            } else if (cs && cm->type == cs->atom_xdnd_leave) {
                x11_dnd_leave(s, cs, cm);
            } else if (cs && cm->type == cs->atom_xdnd_drop) {
                x11_dnd_drop(s, cs, cm);
            } else if (cs && cm->type == cs->atom_xdnd_finished) {
                x11_dnd_finished(s, cs, cm);
            }
        } else if (type == XCB_CREATE_NOTIFY) {
            // Those of a visit are this client's own, and nothing happens in them.
            const xcb_create_notify_event_t *cn = (const xcb_create_notify_event_t *)ev;
            if (cs && cs->dnd_out_active && !synthetic && !x11_dnd_is_visit(cs, cn->window)) x11_dnd_watch_tree(s, cs, cn->window);
        } else if (type >= XCB_DESTROY_NOTIFY && type <= XCB_CIRCULATE_NOTIFY && type != XCB_MAP_REQUEST
                   && ((const xcb_unmap_notify_event_t *)ev)->event != s->xwin) {
            // Every window of the screen, asked for while files are dragged.
            if (cs && !synthetic) x11_dnd_windows_changed(s, cs, ev->full_sequence);
        } else if (type == XCB_CONFIGURE_NOTIFY) {
            const xcb_configure_notify_event_t *cn = (const xcb_configure_notify_event_t *)ev;
            if (cn->window == s->xwin && cn->width > 0u && cn->height > 0u) {
                s->x11_w_px = cn->width;
                s->x11_h_px = cn->height;
            }
            uint32_t nw = 0u, nh = 0u;
            // Keep WM_NORMAL_HINTS PMinSize advisory: ConfigureNotify carries the real X11 drawable
            // size, so clamping up would diverge the wgpu swapchain on tiling WMs or small displays.
            if (x11_configure_size_pt(cn->width, cn->height, effective_scale(s), &nw, &nh)) {
                set_size(s, nw, nh);
            }
        } else if (type == XCB_KEY_PRESS) {
            const xcb_key_press_event_t *kp = (const xcb_key_press_event_t *)ev;
            bool is_rep = x11_repeat_consume_press(
                &s->x11_has_rel, s->x11_last_rel_detail, s->x11_last_rel_time,
                synthetic, (uint8_t)kp->detail, (uint32_t)kp->time, (uint32_t)XCB_CURRENT_TIME);
            if (!s->no_key && s->xkb_st) {
                uint32_t eff_group = x11_effective_group(kp->state, s->x11_has_xkb, s->x11_mod_mode_switch);
                xkb_state_update_mask(s->xkb_st, x11_state_mods(s, kp->state), 0, 0, 0, 0, eff_group);
                xkb_keysym_t xkb_sym = xkb_state_key_get_one_sym(s->xkb_st, kp->detail);
                if (x11_dnd_held(cs) && xkb_sym == XKB_KEY_Control_L) {
                    cs->dnd_ctrl_known = 1u;
                    cs->dnd_ctrl_key = 1u;
                } else if (x11_dnd_held(cs) && xkb_sym == XKB_KEY_Control_R) {
                    cs->dnd_ctrl_known = 1u;
                    cs->dnd_ctrl_key = 1u;
                }
                if (x11_dnd_held(cs) && xkb_sym == XKB_KEY_Escape) {
                    x11_dnd_cancel(s, cs);
                } else {
                    bool core_override = false;
                    xkb_keysym_t core_sym = x11_lookup_core_keysym(s, kp->detail, kp->state, xkb_sym, &core_override);
                    if (core_override) {
                        if (core_sym != XKB_KEY_NoSymbol) {
                            key_down_sym_repeat(s, core_sym, xkb_keysym_to_utf32(core_sym), is_rep);
                        }
                    } else {
                        key_down_repeat(s, kp->detail, is_rep);
                    }
                }
            }
        } else if (type == XCB_KEY_RELEASE) {
            const xcb_key_release_event_t *kr = (const xcb_key_release_event_t *)ev;
            x11_repeat_record_release(
                &s->x11_has_rel, &s->x11_last_rel_detail, &s->x11_last_rel_time,
                s->no_key, synthetic, (uint8_t)kr->detail, (uint32_t)kr->time, (uint32_t)XCB_CURRENT_TIME);
            if (x11_dnd_held(cs) && s->xkb_st) {
                xkb_keysym_t rel_sym = xkb_state_key_get_one_sym(s->xkb_st, kr->detail);
                if (rel_sym == XKB_KEY_Control_L || rel_sym == XKB_KEY_Control_R) {
                    cs->dnd_ctrl_known = 1u;
                    cs->dnd_ctrl_key = 0u;
                }
            }
        } else if (type == XCB_FOCUS_IN || type == XCB_FOCUS_OUT) {
            s->x11_has_rel = false;
            compose_reset(s);
            // A transient grab/ungrab (menu, WM key grab) or pointer-only focus moves no window
            // focus; WHILE_GRABBED carries a real focus change issued during a WM key grab.
            const xcb_focus_in_event_t *fe = (const xcb_focus_in_event_t *)ev;
            if (!s->no_key
                && (fe->mode == XCB_NOTIFY_MODE_NORMAL || fe->mode == XCB_NOTIFY_MODE_WHILE_GRABBED)
                && fe->detail != XCB_NOTIFY_DETAIL_POINTER) {
                bool was_focused = s->focused;
                if (was_focused && type == XCB_FOCUS_OUT) {
                    x11_emit_mods(s, 0u);
                }
                set_focus(s, type == XCB_FOCUS_IN);
                if (!was_focused && s->focused && s->x11_xkb_ev != 0u) {
                    x11_emit_mods(s, x11_pointer_mods(s, s->x11_xkb_raw_mods));
                }
            }
        } else if (type == XCB_MOTION_NOTIFY) {
            if (!s->ignores_mouse) {
                const xcb_motion_notify_event_t *mn = (const xcb_motion_notify_event_t *)ev;
                if (cs) { cs->dnd_event_time = mn->time; cs->dnd_event_seq = ev->full_sequence; }
                if (x11_dnd_held(cs)) {
                    cs->dnd_ctrl_known = 1u;
                    cs->dnd_ctrl_key = (mn->state & XCB_MOD_MASK_CONTROL) != 0u ? 1u : 0u;
                    // The drag began with a look at the pointer that is newer than what came before the grab.
                    if (x11_seq_at_least(ev->full_sequence, cs->dnd_grab_seq)) {
                        x11_dnd_motion(s, cs, mn->root_x, mn->root_y, mn->time, mn->event, mn->child);
                    }
                } else {
                    if (cs) cs->dnd_look_self = mn->event == s->xwin;
                    int16_t ex = mn->event_x, ey = mn->event_y;
                    x11_own_point(s, mn->event, &ex, &ey);
                    push_point(s, EV_MOVE, x11_pointer_mods(s, mn->state), ex / effective_scale(s), ey / effective_scale(s));
                }
            }
        } else if (type == XCB_LEAVE_NOTIFY) {
            if (!s->ignores_mouse && !x11_dnd_held(cs)) {
                const xcb_leave_notify_event_t *ln = (const xcb_leave_notify_event_t *)ev;
                // Keep drags on button 1 intact; X11 sends UNGRAB if release lands outside.
                // Skip GRAB (e.g. click-to-focus replay) and child-window (INFERIOR) crossings.
                if (ln->event == s->xwin
                    && ln->detail != XCB_NOTIFY_DETAIL_INFERIOR
                    && (ln->mode == XCB_NOTIFY_MODE_UNGRAB
                        || (ln->mode == XCB_NOTIFY_MODE_NORMAL
                            && ((uint32_t)ln->state & XCB_BUTTON_MASK_1) == 0u))) {
                    push_point(s, EV_MOVE, x11_pointer_mods(s, ln->state), -1.0, -1.0);
                }
            }
        } else if (type == XCB_BUTTON_PRESS || type == XCB_BUTTON_RELEASE) {
            if (!s->ignores_mouse) {
                const xcb_button_press_event_t *bp = (const xcb_button_press_event_t *)ev;
                uint32_t btn = 0u;
                int16_t ex = bp->event_x, ey = bp->event_y;
                x11_own_point(s, bp->event, &ex, &ey);
                if (cs) { cs->dnd_event_time = bp->time; cs->dnd_event_seq = ev->full_sequence; }
                // A new press gives up a drop that the other program has not answered.
                if (cs && (cs->dnd_drop_waits || cs->dnd_up) && type == XCB_BUTTON_PRESS) x11_dnd_cancel(s, cs);
                if (x11_dnd_held(cs) && bp->detail == 1u) {
                    if (type == XCB_BUTTON_RELEASE) {
                        cs->dnd_ctrl_known = 1u;
                        cs->dnd_ctrl_key = (bp->state & XCB_MOD_MASK_CONTROL) != 0u ? 1u : 0u;
                        x11_dnd_release(s, cs, bp->root_x, bp->root_y, bp->time, bp->event, bp->child);
                    }
                } else if (x11_button_code(bp->detail, &btn)) {
                    push_point(s, type == XCB_BUTTON_PRESS ? EV_DOWN : EV_UP, x11_pointer_mods(s, bp->state) | (btn << UI_BUTTON_SHIFT),
                        ex / effective_scale(s), ey / effective_scale(s));
                } else if (type == XCB_BUTTON_PRESS && (bp->detail == 8 || bp->detail == 9)) {
                    uint32_t id = bp->detail == 8 ? UI_HOTKEY_MOUSE_BACK : UI_HOTKEY_MOUSE_FORWARD;
                    ui_linux_push(s, (HostEvent){ .kind = UI_EV_HOTKEY, .a = (int32_t)id, .t_ns = mono_ns() });
                } else if (type == XCB_BUTTON_PRESS && (bp->detail == 4 || bp->detail == 5)) {
                    // EV_SCROLL carries no point; emit EV_MOVE first with the same timestamp so
                    // the wheel hits the event's logical position with no tick in between.
                    uint32_t mods = x11_pointer_mods(s, bp->state);
                    float es = effective_scale(s);
                    uint64_t ts = mono_ns();
                    ui_linux_push(s, (HostEvent){ .kind = EV_MOVE, .mods = mods,
                                                  .a = clamp_fp16(ex / es),
                                                  .b = clamp_fp16(ey / es), .t_ns = ts });
                    ui_linux_push(s, (HostEvent){ .kind = EV_SCROLL, .mods = mods | UI_WHEEL_NOTCH,
                                                  .b = (bp->detail == 4 ? 120 : -120) * 16, .t_ns = ts });
                }
            }
        } else if (type == XCB_SELECTION_CLEAR) {
            const xcb_selection_clear_event_t *sc = (const xcb_selection_clear_event_t *)ev;
            if (cs && cs->dnd_out_active && cs->atom_xdnd_selection != XCB_ATOM_NONE
                && sc->selection == cs->atom_xdnd_selection) {
                // Another program has it now: it is not this window's to give up any more.
                cs->dnd_sel_lost = true;
                x11_dnd_cancel(s, cs);
            } else if (cs && cs->atom_clipboard != XCB_ATOM_NONE && sc->selection == cs->atom_clipboard) {
                files_lock();
                files_forget(cs);
                files_unlock();
                pthread_mutex_lock(&g_x11_clip_mu);
                cs->owns_sel = false;
                cs->has_local = false;
                free(cs->buf);
                cs->buf = NULL;
                cs->len = 0u;
                pthread_mutex_unlock(&g_x11_clip_mu);
                x11_clip_clear_pend(cs);
            }
        } else if (type == XCB_SELECTION_REQUEST) {
            x11_clip_handle_request(s, cs, (const xcb_selection_request_event_t *)ev);
        } else if (type == XCB_SELECTION_NOTIFY) {
            const xcb_selection_notify_event_t *sn = (const xcb_selection_notify_event_t *)ev;
            if (cs && cs->reading && sn->selection == cs->read_selection && sn->requestor == s->xwin && sn->target == cs->read_target) {
                if (sn->property == XCB_ATOM_NONE) {
                    cs->read_done = true;
                    cs->read_ok = false;
                } else {
                    x11_clip_read_prop(s, cs, sn->property);
                }
            }
        } else if (type == XCB_PROPERTY_NOTIFY) {
            const xcb_property_notify_event_t *pn = (const xcb_property_notify_event_t *)ev;
            if (cs && pn->state == XCB_PROPERTY_DELETE) x11_clip_incr_next(s, cs, pn->window, pn->atom);
            if (cs && cs->reading && cs->read_incr && pn->window == s->xwin && pn->atom == cs->atom_prop && pn->state == XCB_PROPERTY_NEW_VALUE) {
                x11_clip_read_prop(s, cs, cs->atom_prop);
            } else if (!synthetic && s->xroot0 != XCB_WINDOW_NONE
                       && pn->window == s->xroot0 && pn->atom == XCB_ATOM_RESOURCE_MANAGER
                       && (pn->state == XCB_PROPERTY_NEW_VALUE || pn->state == XCB_PROPERTY_DELETE)) {
                scale_dirty = true;
            } else if (!s->no_key && s->xkb_ctx && s->xkb_rules_names != XCB_ATOM_NONE
                       && pn->window == s->xroot && pn->atom == s->xkb_rules_names
                       && pn->state == XCB_PROPERTY_NEW_VALUE) {
                x11_load_xkb_keymap(s, false);
            } else if (s->x11_withdraw_state != X11_WITHDRAW_IDLE && !synthetic
                       && s->wm_state != XCB_ATOM_NONE
                       && pn->window == s->xwin && pn->atom == s->wm_state
                       && x11_seq_at_least(ev->full_sequence, s->x11_withdraw_seq)) {
                if (pn->state == XCB_PROPERTY_DELETE
                    || (pn->state == XCB_PROPERTY_NEW_VALUE && x11_wm_state_withdrawn(s))) {
                    x11_finish_withdraw(s);
                }
            } else if (!synthetic && s->x11_mapped && x11_can_sync_wm_state(s)
                       && s->net_state != XCB_ATOM_NONE && s->net_full != XCB_ATOM_NONE
                       && pn->window == s->xwin && pn->atom == s->net_state) {
                if (pn->state == XCB_PROPERTY_DELETE) {
                    x11_observe_fullscreen(s, false);
                } else if (pn->state == XCB_PROPERTY_NEW_VALUE) {
                    x11_sync_net_wm_state(s);
                }
            }
        } else if (type == XCB_EXPOSE) {
            const xcb_expose_event_t *ex = (const xcb_expose_event_t *)ev;
            if (ex->window == s->xwin && ex->count == 0u) exposed = true;
        } else if (type == XCB_MAP_NOTIFY) {
            const xcb_map_notify_event_t *mn = (const xcb_map_notify_event_t *)ev;
            if (mn->window == s->xwin) {
                exposed = true;
                if (!synthetic && x11_can_sync_wm_state(s)
                    && (s->x11_mapped || x11_seq_at_least(ev->full_sequence, s->x11_map_seq))) {
                    s->x11_mapped = true;
                    x11_sync_net_wm_state(s);
                }
            }
        } else if (s->x11_xkb_ev != 0u && type == s->x11_xkb_ev && !s->no_key) {
            // XKB MapNotify/NewKeyboardNotify carry only the changed range, not the keysym payload
            // at send time: refresh immediately so persistent remaps, layout switches, and delayed
            // synthetic typing see the update (a remap restored before drain cannot be recovered).
            uint8_t sub = ((const uint8_t *)ev)[1];
            if (sub == 0u) {
                XkbNewKbdNotifyWire nk;
                memcpy(&nk, ev, sizeof(nk));
                if (s->x11_xkb_core_dev == 0u || nk.device_id == s->x11_xkb_core_dev || nk.old_device_id == s->x11_xkb_core_dev) {
                    if ((nk.changed & X11_XKB_NKN_DEVICE_ID_MASK) != 0u && nk.device_id != 0u) s->x11_xkb_core_dev = nk.device_id;
                    if ((nk.changed & (X11_XKB_NKN_KEYCODES_MASK | X11_XKB_NKN_DEVICE_ID_MASK)) != 0u) {
                        if (nk.min_key_code >= 8u && nk.max_key_code >= nk.min_key_code
                            && (nk.min_key_code != s->x11_min_kc || nk.max_key_code != s->x11_max_kc)) {
                            free(s->x11_syms);
                            s->x11_syms = NULL;
                            s->x11_syms_per_kc = 0u;
                            s->x11_min_kc = nk.min_key_code;
                            s->x11_max_kc = nk.max_key_code;
                        }
                        if (s->x11_min_kc >= 8u && s->x11_max_kc >= s->x11_min_kc) {
                            x11_keymap_refresh(s, s->x11_min_kc, (uint8_t)(s->x11_max_kc - s->x11_min_kc + 1u), false);
                            x11_keymap_refresh_mods(s);
                            if (s->xkb_ctx) x11_load_xkb_keymap(s, false);
                        }
                    }
                }
            } else if (sub == 1u) {
                XkbMapNotifyWire xm;
                memcpy(&xm, ev, sizeof(xm));
                if (s->x11_xkb_core_dev == 0u || xm.device_id == s->x11_xkb_core_dev) {
                    bool refreshed_mods = false;
                    if ((xm.changed & X11_XKB_KEY_SYMS_MASK) != 0u && xm.n_key_syms > 0u) {
                        refreshed_mods = x11_handle_keysym_change(s, xm.first_key_sym, xm.n_key_syms);
                    }
                    if (!refreshed_mods && (xm.changed & X11_XKB_MOD_MAP_MASK) != 0u) {
                        x11_keymap_refresh_mods(s);
                    }
                }
            } else if (sub == 2u) {
                XkbStateNotifyWire sn;
                memcpy(&sn, ev, sizeof(sn));
                if ((s->x11_xkb_core_dev == 0u || sn.device_id == s->x11_xkb_core_dev)
                    && (sn.changed & X11_XKB_STATE_MOD_MASK) != 0u) {
                    s->x11_xkb_raw_mods = sn.mods;
                    if (s->focused) x11_emit_mods(s, x11_pointer_mods(s, sn.mods));
                }
            }
        } else if (type == XCB_MAPPING_NOTIFY && !s->no_key) {
            const xcb_mapping_notify_event_t *mp = (const xcb_mapping_notify_event_t *)ev;
            if (mp->request == XCB_MAPPING_KEYBOARD && s->x11_xkb_ev == 0u) {
                (void)x11_handle_keysym_change(s, mp->first_keycode, mp->count);
            } else if (mp->request == XCB_MAPPING_MODIFIER) {
                x11_keymap_refresh_mods(s);
            }
        }
        free(ev);
        if (s->dead) break;
    }
    if (cs && cs->dnd_up && !s->dead) x11_dnd_let_go(s, cs);
    // A drag gives the app no event: it is woken to look, and does not sleep with a drop to take.
    X11DndLook is = x11_dnd_look(cs);
    if (was.phase != is.phase || was.out != is.out || was.action != is.action || was.x != is.x || was.y != is.y) ui_linux_wake(s);
    if (cs) x11_clip_incr_sweep(cs);
    if (s->x11_withdraw_state == X11_WITHDRAW_SHOW_PENDING && !s->dead
        && mono_ns() >= s->x11_withdraw_deadline_ns) {
        x11_finish_withdraw(s);
    }
    // Coalesce DELETE + NEW_VALUE bursts (such as `xrdb -load`) into one GetProperty roundtrip.
    if (scale_dirty && !s->dead) x11_refresh_display_scale(s);
    if (exposed) ui_linux_request_repaint(s);
}

UI_LINUX_INTERNAL uint64_t x11_clipboard_write(LinuxShell *s, const uint8_t *text, size_t len) {
    if (!s || !s->xcb || !s->xwin || (len > 0u && !text) || len > X11_CLIP_MAX) return 0uLL;
    if (xcb_connection_has_error(s->xcb)) { shell_die(s); return 0uLL; }
    X11ClipState *cs = x11_clip_find(s);
    if (!cs) return 0uLL;
    if (len == 0u) {
        pthread_mutex_lock(&g_x11_clip_mu);
        ui_linux_scrub(cs->buf, cs->len);
        free(cs->buf);
        cs->buf = NULL;
        cs->len = 0u;
        cs->has_local = false;
        cs->owns_sel = false;
        pthread_mutex_unlock(&g_x11_clip_mu);
        files_lock();
        files_drop();
        files_unlock();
        x11_clip_clear_pend(cs);
        if (cs->atom_clipboard == XCB_ATOM_NONE) return 0uLL;
        xcb_set_selection_owner(s->xcb, XCB_WINDOW_NONE, cs->atom_clipboard, XCB_CURRENT_TIME);
        if (xcb_flush(s->xcb) <= 0 || xcb_connection_has_error(s->xcb)) {
            shell_die(s);
            return 0uLL;
        }
        // Sync with the X server so a subsequent read on a sibling connection observes the clear.
        xcb_get_selection_owner_reply_t *clr = xcb_get_selection_owner_reply(
            s->xcb, xcb_get_selection_owner(s->xcb, cs->atom_clipboard), NULL
        );
        if (!clr && xcb_connection_has_error(s->xcb)) {
            shell_die(s);
            return 0uLL;
        }
        free(clr);
        return 1uLL;
    }
    uint8_t *dup = malloc(len);
    if (!dup) return 0uLL;
    memcpy(dup, text, len);
    pthread_mutex_lock(&g_x11_clip_mu);
    free(cs->buf);
    cs->buf = dup;
    cs->len = len;
    cs->has_local = true;
    cs->owns_sel = false;
    pthread_mutex_unlock(&g_x11_clip_mu);
    x11_clip_clear_pend(cs);
    if (cs->atom_clipboard != XCB_ATOM_NONE) {
        xcb_set_selection_owner(s->xcb, s->xwin, cs->atom_clipboard, XCB_CURRENT_TIME);
        xcb_flush(s->xcb);
        xcb_get_selection_owner_reply_t *own = xcb_get_selection_owner_reply(
            s->xcb, xcb_get_selection_owner(s->xcb, cs->atom_clipboard), NULL
        );
        bool owns = (own != NULL && own->owner == s->xwin);
        free(own);
        pthread_mutex_lock(&g_x11_clip_mu);
        cs->owns_sel = owns;
        pthread_mutex_unlock(&g_x11_clip_mu);
    }
    // The staged files go with the text only while this window really holds the selection.
    pthread_mutex_lock(&g_x11_clip_mu);
    bool owns_sel = cs->owns_sel;
    pthread_mutex_unlock(&g_x11_clip_mu);
    files_lock();
    if (owns_sel) files_hold(cs);
    else files_drop();
    files_unlock();
    return 1uLL;
}

// Converts one CLIPBOARD target and waits for it within the text limits. NULL when it does not
// come; the buffer, at most X11_CLIP_MAX, is the caller's to free.
static uint8_t *x11_clip_take_target(
    LinuxShell *s, X11ClipState *cs, xcb_atom_t selection, xcb_atom_t tgt,
    xcb_timestamp_t time, size_t *len_out
) {
    *len_out = 0u;
    if (!cs || cs->atom_prop == XCB_ATOM_NONE || tgt == XCB_ATOM_NONE || cs->reading) return NULL;
    xcb_delete_property(s->xcb, s->xwin, cs->atom_prop);
    free(cs->read_buf);
    cs->read_buf = NULL;
    cs->read_len = 0u;
    cs->read_cap = 0u;
    cs->reading = true;
    cs->read_done = false;
    cs->read_ok = false;
    cs->read_incr = false;
    cs->read_target = tgt;
    cs->read_selection = selection;
    xcb_convert_selection(s->xcb, s->xwin, selection, tgt, cs->atom_prop, time);
    xcb_flush(s->xcb);
    int xfd = xcb_get_file_descriptor(s->xcb);
    uint64_t start_ns = mono_ns();
    uint64_t deadline = start_ns + X11_CLIP_TIMEOUT_NS;
    uint64_t hard_end = start_ns + X11_CLIP_HARD_TIMEOUT_NS;
    size_t last_len = 0u;
    bool last_incr = false;
    for (;;) {
        pump_x11(s);
        if (xcb_connection_has_error(s->xcb)) { shell_die(s); break; }
        if (cs->read_done) break;
        uint64_t now = mono_ns();
        if (cs->read_incr && (!last_incr || cs->read_len > last_len)) {
            last_incr = true;
            last_len = cs->read_len;
            uint64_t ext = now + X11_CLIP_TIMEOUT_NS;
            deadline = ext < hard_end ? ext : hard_end;
        }
        if (now >= deadline) break;
        int rem = (int)((deadline - now + 999999uLL) / 1000000uLL);
        if (rem > 50) rem = 50;
        struct pollfd pfd = { .fd = xfd, .events = POLLIN };
        int pr = poll(&pfd, 1, rem);
        if (pr < 0 && errno == EINTR) continue;
        if (pr < 0 || (pfd.revents & (POLLHUP | POLLERR | POLLNVAL))) {
            if (pr > 0) shell_die(s);
            break;
        }
    }
    cs->reading = false;
    uint8_t *got = cs->read_buf;
    size_t got_len = cs->read_ok ? cs->read_len : 0u;
    cs->read_buf = NULL;
    cs->read_len = 0u;
    cs->read_cap = 0u;
    if (!got || got_len == 0u) {
        free(got);
        return NULL;
    }
    *len_out = got_len;
    return got;
}

UI_LINUX_INTERNAL uint64_t x11_clipboard_read(LinuxShell *s, uint8_t *out, uint64_t cap) {
    if (!s || !s->xcb || !s->xwin) return 0uLL;
    if (xcb_connection_has_error(s->xcb)) { shell_die(s); return 0uLL; }
    X11ClipState *cs = x11_clip_find(s);
    if (!cs || cs->reading) return 0uLL;
    pump_x11(s);
    if (s->dead || xcb_connection_has_error(s->xcb)) { shell_die(s); return 0uLL; }
    if (out && cap > 0uLL && cs->pend && cs->pend_len > 0u) {
        bool fresh = (mono_ns() - cs->pend_ns) <= X11_CLIP_PEND_TTL_NS;
        uint64_t ret = fresh ? x11_clip_copy_out(cs->pend, cs->pend_len, out, cap) : 0uLL;
        x11_clip_clear_pend(cs);
        if (fresh) return ret;
    } else if (cs->pend) {
        x11_clip_clear_pend(cs);
    }
    if (cs->atom_clipboard == XCB_ATOM_NONE) {
        return cs->has_local ? x11_clip_copy_out(cs->buf, cs->len, out, cap) : 0uLL;
    }
    xcb_get_selection_owner_reply_t *own = xcb_get_selection_owner_reply(
        s->xcb, xcb_get_selection_owner(s->xcb, cs->atom_clipboard), NULL
    );
    bool have_own = (own != NULL);
    xcb_window_t owner_win = own ? own->owner : XCB_WINDOW_NONE;
    free(own);
    if (have_own && owner_win != s->xwin && cs->owns_sel) {
        pthread_mutex_lock(&g_x11_clip_mu);
        cs->owns_sel = false;
        cs->has_local = false;
        free(cs->buf);
        cs->buf = NULL;
        cs->len = 0u;
        pthread_mutex_unlock(&g_x11_clip_mu);
    }
    if (owner_win == s->xwin) return x11_clip_copy_out(cs->buf, cs->len, out, cap);
    if (owner_win == XCB_WINDOW_NONE) {
        return cs->has_local ? x11_clip_copy_out(cs->buf, cs->len, out, cap) : 0uLL;
    }
    // Another client owns CLIPBOARD; discard any local fallback so stale text is never pasted.
    if (cs->has_local || cs->buf) {
        pthread_mutex_lock(&g_x11_clip_mu);
        cs->has_local = false;
        free(cs->buf);
        cs->buf = NULL;
        cs->len = 0u;
        pthread_mutex_unlock(&g_x11_clip_mu);
    }
    uint64_t peer_copied = 0uLL;
    if (x11_clip_copy_peer(s, owner_win, cs->atom_clipboard, out, cap, &peer_copied)) {
        return peer_copied;
    }
    if (cs->atom_prop == XCB_ATOM_NONE) return 0uLL;
    xcb_atom_t targets[3] = { cs->atom_utf8, cs->atom_text_plain_utf8, XCB_ATOM_STRING };
    uint8_t *got = NULL;
    size_t got_len = 0u;
    for (uint32_t ti = 0u; ti < 3u; ti++) {
        xcb_atom_t tgt = targets[ti];
        if (tgt == XCB_ATOM_NONE) continue;
        got = x11_clip_take_target(s, cs, cs->atom_clipboard, tgt, XCB_CURRENT_TIME, &got_len);
        if (got) break;
        if (!cs->read_done) break; // Timed out; avoid compounding waits across targets.
    }
    if (!got || got_len == 0u) {
        free(got);
        return 0uLL;
    }
    if (!out || cap == 0uLL) {
        cs->pend = got;
        cs->pend_len = got_len;
        cs->pend_ns = mono_ns();
        return (uint64_t)got_len;
    }
    uint64_t ret = x11_clip_copy_out(got, got_len, out, cap);
    free(got);
    return ret;
}

// The files another program copied, in the format Wayland also returns: a line with `copy` or
// `cut` and then an address a line. 0 when there are none, or when they are our own.
UI_LINUX_INTERNAL uint64_t x11_clip_files_read(LinuxShell *s, uint8_t *out, uint64_t cap) {
    if (!s || s->dead || s->kind != UI_SURFACE_XCB || !s->xcb || !s->xwin || !out || cap < 16uLL) return 0uLL;
    if (xcb_connection_has_error(s->xcb)) { shell_die(s); return 0uLL; }
    X11ClipState *cs = x11_clip_find(s);
    if (!cs || cs->atom_clipboard == XCB_ATOM_NONE) return 0uLL;
    pump_x11(s);
    if (s->dead || xcb_connection_has_error(s->xcb)) { shell_die(s); return 0uLL; }
    xcb_get_selection_owner_reply_t *own = xcb_get_selection_owner_reply(
        s->xcb, xcb_get_selection_owner(s->xcb, cs->atom_clipboard), NULL
    );
    xcb_window_t owner_win = own ? own->owner : XCB_WINDOW_NONE;
    free(own);
    if (owner_win == XCB_WINDOW_NONE || owner_win == s->xwin) return 0uLL;
    // Another window of this process: its files were staged here, so nothing is asked across.
    bool in_process = false;
    uint8_t *peer_data = NULL;
    size_t peer_len = 0u;
    pthread_mutex_lock(&g_x11_clip_mu);
    files_lock();
    for (uint32_t i = 0u; i < UI_MAX_WINDOWS; i++) {
        const X11ClipState *pcs = &g_x11_clip[i];
        const LinuxShell *peer = pcs->owner;
        if (!peer || peer == s || atomic_load_explicit(&peer->dead, memory_order_acquire) ||
            peer->xwin != owner_win || !pcs->owns_sel) continue;
        in_process = true;
        if (files_owned_by(pcs)) peer_data = files_snapshot(pcs, FILES_GNOME, &peer_len);
        break;
    }
    files_unlock();
    pthread_mutex_unlock(&g_x11_clip_mu);
    if (in_process) {
        if (!peer_data) return 0uLL;
        uint64_t ret = x11_clip_copy_out(peer_data, peer_len, out, cap);
        free(peer_data);
        return ret;
    }
    // Something else holds it: what we staged is no longer on the clipboard.
    files_lock();
    files_forget(cs);
    files_unlock();
    // Ask what it offers first, as some programs answer a target they do not have by hanging.
    size_t tlen = 0u;
    uint8_t *targets = x11_clip_take_target(s, cs, cs->atom_clipboard, cs->atom_targets, XCB_CURRENT_TIME, &tlen);
    if (!targets) return 0uLL;
    bool has_list = false, has_gnome = false, has_kde = false;
    for (size_t i = 0u; i + 4u <= tlen; i += 4u) {
        uint32_t atom = 0u;
        memcpy(&atom, targets + i, 4u);
        if (atom == cs->atom_uri_list) has_list = true;
        else if (atom == cs->atom_files_gnome) has_gnome = true;
        else if (atom == cs->atom_files_kde) has_kde = true;
    }
    free(targets);
    if (has_gnome) {
        size_t glen = 0u;
        uint8_t *got = x11_clip_take_target(s, cs, cs->atom_clipboard, cs->atom_files_gnome, XCB_CURRENT_TIME, &glen);
        if (got) {
            uint64_t ret = x11_clip_copy_out(got, glen, out, cap);
            free(got);
            return ret;
        }
    }
    if (!has_list) return 0uLL;
    bool cut = false;
    if (has_kde) {
        size_t mlen = 0u;
        uint8_t *mark = x11_clip_take_target(s, cs, cs->atom_clipboard, cs->atom_files_kde, XCB_CURRENT_TIME, &mlen);
        if (mark) {
            cut = mlen > 0u && mark[0] == '1';
            free(mark);
        }
    }
    size_t head = cut ? 4u : 5u;
    if (cap <= head) return 0uLL;
    size_t llen = 0u;
    uint8_t *list = x11_clip_take_target(s, cs, cs->atom_clipboard, cs->atom_uri_list, XCB_CURRENT_TIME, &llen);
    if (!list || llen == 0u || llen > (size_t)cap - head) {
        free(list);
        return 0uLL;
    }
    memcpy(out, cut ? "cut\n" : "copy\n", head);
    memcpy(out + head, list, llen);
    free(list);
    return (uint64_t)(head + llen);
}

// --- Dragging files to and from other programs (XDND version 5) -------------------------------

#define X11_DND_MAX_TYPES     64u
#define X11_DND_DROP_WAIT_NS  3000000000uLL
#define X11_DND_REFUSE_NS     500000000uLL
#define X11_DND_ASKS          8u
#define X11_DND_CHECK_NS      250000000uLL

// One 32-bit property value, which is how XDND announces versions and windows.
static bool x11_dnd_get_atom(LinuxShell *s, xcb_window_t win, xcb_atom_t prop, uint32_t *value) {
    if (win == XCB_WINDOW_NONE || prop == XCB_ATOM_NONE) return false;
    xcb_get_property_reply_t *r = xcb_get_property_reply(
        s->xcb, xcb_get_property(s->xcb, 0, win, prop, XCB_GET_PROPERTY_TYPE_ANY, 0u, 1u), NULL);
    bool ok = r && r->format == 32u && r->bytes_after == 0u && xcb_get_property_value_length(r) == 4;
    if (ok) memcpy(value, xcb_get_property_value(r), 4u);
    free(r);
    return ok;
}

static uint32_t x11_dnd_aware(LinuxShell *s, X11ClipState *cs, xcb_window_t win) {
    uint32_t v = 0u;
    if (!x11_dnd_get_atom(s, win, cs->atom_xdnd_aware, &v) || v == 0u) return 0u;
    return v > 5u ? 5u : v;
}

// The window that takes the drop, and the window its messages go to: XDND 5 lets a target hand
// them to a proxy, which must point at itself, while the messages still name the window the
// pointer is over, so that the answers come from that one.
static xcb_window_t x11_dnd_resolve(
    LinuxShell *s, X11ClipState *cs, xcb_window_t win, xcb_window_t *deliver, uint32_t *ver
) {
    uint32_t v = x11_dnd_aware(s, cs, win);
    if (v == 0u) return XCB_WINDOW_NONE;
    xcb_window_t to = win;
    uint32_t proxy = 0u, back = 0u;
    if (x11_dnd_get_atom(s, win, cs->atom_xdnd_proxy, &proxy)
        && proxy != XCB_WINDOW_NONE && proxy != (uint32_t)win
        && x11_dnd_get_atom(s, (xcb_window_t)proxy, cs->atom_xdnd_proxy, &back) && back == proxy) {
        uint32_t pv = x11_dnd_aware(s, cs, (xcb_window_t)proxy);
        if (pv != 0u) { to = (xcb_window_t)proxy; v = pv; }
    }
    if (ver) *ver = v;
    if (deliver) *deliver = to;
    return win;
}

// The deepest window at a root point, and whether this window is on the way down to it. The
// topmost window is what counts: one lying over this window takes the drop even if the point is
// over this window's rectangle. The deepest window that accepts drops is the target. The windows are
// those of now and not of the event that asks: x11_dnd_windows_changed tells whether they are the same.
static xcb_window_t x11_dnd_find_target(
    LinuxShell *s, X11ClipState *cs, int16_t rx, int16_t ry,
    bool *over_self, xcb_window_t *deliver, uint32_t *ver
) {
    xcb_window_t cur = s->xroot, best = XCB_WINDOW_NONE;
    uint32_t best_ver = 0u;
    bool self = false;
    cs->dnd_look_top = XCB_WINDOW_NONE;
    for (uint32_t depth = 0u; depth < 32u; depth++) {
        xcb_translate_coordinates_cookie_t ask = xcb_translate_coordinates(s->xcb, s->xroot, cur, rx, ry);
        cs->dnd_look_seq = ask.sequence;
        xcb_translate_coordinates_reply_t *tr = xcb_translate_coordinates_reply(s->xcb, ask, NULL);
        if (!tr) break;
        xcb_window_t child = tr->child;
        free(tr);
        if (depth == 0u) cs->dnd_look_top = child;
        if (child == XCB_WINDOW_NONE) break;
        cur = child;
        if (cur == s->xwin) self = true;
        uint32_t v = x11_dnd_aware(s, cs, cur);
        if (v != 0u) { best = cur; best_ver = v; }
    }
    cs->dnd_look_self = self;
    if (over_self) *over_self = self;
    if (self || best == XCB_WINDOW_NONE) {
        if (deliver) *deliver = XCB_WINDOW_NONE;
        return XCB_WINDOW_NONE;
    }
    return x11_dnd_resolve(s, cs, best, deliver, ver ? ver : &best_ver);
}

// Where a root point falls in this window, in points, and whether it falls inside at all.
static bool x11_dnd_inside(LinuxShell *s, int16_t rx, int16_t ry, float *x, float *y) {
    xcb_translate_coordinates_reply_t *tr = xcb_translate_coordinates_reply(
        s->xcb, xcb_translate_coordinates(s->xcb, s->xroot, s->xwin, rx, ry), NULL);
    if (!tr || !tr->same_screen) { free(tr); return false; }
    int32_t wx = tr->dst_x, wy = tr->dst_y;
    free(tr);
    float es = effective_scale(s);
    if (wx < 0 || wy < 0 || (float)wx >= (float)s->w_pt * es || (float)wy >= (float)s->h_pt * es) return false;
    if (x) *x = (float)wx / es;
    if (y) *y = (float)wy / es;
    return true;
}

static void x11_dnd_send_to(
    LinuxShell *s, xcb_window_t to, xcb_window_t win, xcb_atom_t type,
    uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e
) {
    if (to == XCB_WINDOW_NONE || type == XCB_ATOM_NONE) return;
    xcb_client_message_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.response_type = XCB_CLIENT_MESSAGE;
    ev.format = 32u;
    ev.window = win;
    ev.type = type;
    ev.data.data32[0] = a;
    ev.data.data32[1] = b;
    ev.data.data32[2] = c;
    ev.data.data32[3] = d;
    ev.data.data32[4] = e;
    xcb_send_event(s->xcb, 0, to, XCB_EVENT_MASK_NO_EVENT, (const char *)&ev);
    xcb_flush(s->xcb);
}

static void x11_dnd_send(
    LinuxShell *s, xcb_window_t to, xcb_atom_t type,
    uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e
) {
    x11_dnd_send_to(s, to, to, type, a, b, c, d, e);
}

// The types the source offers. More than three, so XdndEnter points at this list.
static void x11_dnd_set_types(LinuxShell *s, X11ClipState *cs, xcb_window_t on) {
    if (cs->atom_xdnd_type_list == XCB_ATOM_NONE) return;
    xcb_atom_t types[4] = {
        cs->atom_uri_list, cs->atom_text_plain, cs->atom_text_plain_utf8, cs->atom_utf8,
    };
    xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, on,
                        cs->atom_xdnd_type_list, XCB_ATOM_ATOM, 32u, 4u, types);
}

static bool x11_dnd_copy_held(const LinuxShell *s, const X11ClipState *cs) {
    if (cs->dnd_ctrl_known) return cs->dnd_ctrl_key != 0u;
    if (s->x11_has_xkb) return (s->x11_xkb_raw_mods & XCB_MOD_MASK_CONTROL) != 0u;
    return (s->x11_last_mods & MOD_PRIMARY) != 0u;
}

// The window that is the source of a new visit: a new one, or the one that has rested the longest.
static void x11_dnd_new_visit(LinuxShell *s, X11ClipState *cs) {
    uint32_t n = 0u, at = 0u;
    while (n < X11_DND_VISITS && cs->dnd_visits[n].win != XCB_WINDOW_NONE) n++;
    for (uint32_t i = 1u; i < n; i++) {
        bool rests = !cs->dnd_visits[i].owed, rested = !cs->dnd_visits[at].owed;
        if (rests != rested ? rests : cs->dnd_visits[i].used < cs->dnd_visits[at].used) at = i;
    }
    // One that is owed an answer is never used again: with no room left it is let go of, and not
    // destroyed, as the answer may still be sent to it.
    if (n < X11_DND_VISITS / 4u || cs->dnd_visits[at].owed) {
        if (n < X11_DND_VISITS) at = n;
        uint32_t hidden = 1u;
        cs->dnd_visits[at].win = xcb_generate_id(s->xcb);
        xcb_create_window(s->xcb, 0u, cs->dnd_visits[at].win, s->xroot, -1, -1, 1u, 1u, 0u,
                          XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, XCB_CW_OVERRIDE_REDIRECT, &hidden);
        x11_dnd_set_types(s, cs, cs->dnd_visits[at].win);
    }
    cs->dnd_visits[at].owed = false;
    cs->dnd_visits[at].used = ++cs->dnd_visit_count;
    pthread_mutex_lock(&g_x11_clip_mu);
    cs->dnd_visit = cs->dnd_visits[at].win;
    pthread_mutex_unlock(&g_x11_clip_mu);
}

static bool x11_dnd_is_visit(const X11ClipState *cs, xcb_window_t win) {
    for (uint32_t i = 0u; i < X11_DND_VISITS; i++) if (cs->dnd_visits[i].win == win) return true;
    return false;
}

static void x11_dnd_visit_owes(X11ClipState *cs, xcb_window_t visit, bool owed) {
    for (uint32_t i = 0u; i < X11_DND_VISITS; i++) {
        if (visit != XCB_WINDOW_NONE && cs->dnd_visits[i].win == visit) cs->dnd_visits[i].owed = owed;
    }
}

static void x11_dnd_enter_target(
    LinuxShell *s, X11ClipState *cs, xcb_window_t tgt, xcb_window_t deliver, uint32_t ver
) {
    cs->dnd_target = tgt;
    cs->dnd_deliver = deliver != XCB_WINDOW_NONE ? deliver : tgt;
    cs->dnd_out_version = (uint8_t)(ver > 5u ? 5u : (ver == 0u ? 1u : ver));
    x11_dnd_new_visit(s, cs);
    uint32_t flags = ((uint32_t)cs->dnd_out_version << 24) | 1u;
    x11_dnd_send_to(s, cs->dnd_deliver, cs->dnd_target, cs->atom_xdnd_enter,
                    cs->dnd_visit, flags, cs->atom_uri_list, cs->atom_text_plain, cs->atom_utf8);
    cs->dnd_status_wait = false;
    cs->dnd_pos_pending = false;
    cs->dnd_sent = false;
}

static void x11_dnd_send_position(LinuxShell *s, X11ClipState *cs, xcb_timestamp_t time) {
    if (cs->dnd_target == XCB_WINDOW_NONE) return;
    uint32_t packed = ((uint32_t)(uint16_t)cs->dnd_root_x << 16) | (uint32_t)(uint16_t)cs->dnd_root_y;
    xcb_atom_t action = cs->dnd_out_copy ? cs->atom_xdnd_action_copy : cs->atom_xdnd_action_move;
    x11_dnd_send_to(s, cs->dnd_deliver, cs->dnd_target, cs->atom_xdnd_position,
                    cs->dnd_visit, 0u, packed, (uint32_t)time, action);
    cs->dnd_sent_x = cs->dnd_root_x;
    cs->dnd_sent_y = cs->dnd_root_y;
    cs->dnd_sent_copy = cs->dnd_out_copy;
    cs->dnd_sent = true;
    cs->dnd_status_wait = true;
    cs->dnd_pos_pending = false;
}

static void x11_dnd_leave_target(LinuxShell *s, X11ClipState *cs) {
    if (cs->dnd_target != XCB_WINDOW_NONE && cs->dnd_status_wait) x11_dnd_visit_owes(cs, cs->dnd_visit, true);
    if (cs->dnd_target != XCB_WINDOW_NONE && !cs->dnd_dropped) {
        xcb_window_t to = cs->dnd_deliver != XCB_WINDOW_NONE ? cs->dnd_deliver : cs->dnd_target;
        x11_dnd_send_to(s, to, cs->dnd_target, cs->atom_xdnd_leave, cs->dnd_visit, 0u, 0u, 0u, 0u);
    }
    cs->dnd_target = XCB_WINDOW_NONE;
    cs->dnd_deliver = XCB_WINDOW_NONE;
    cs->dnd_target_ok = false;
    cs->dnd_drop_waits = false;
    cs->dnd_status_wait = false;
    cs->dnd_pos_pending = false;
    cs->dnd_sent = false;
}

// Gives XdndSelection up with the time it was taken with, so a selection another program has
// taken since stays that program's.
static void x11_dnd_give_selection(LinuxShell *s, X11ClipState *cs) {
    if (cs->dnd_sel_lost || cs->atom_xdnd_selection == XCB_ATOM_NONE) return;
    xcb_set_selection_owner(s->xcb, XCB_WINDOW_NONE, cs->atom_xdnd_selection, cs->dnd_sel_time);
    cs->dnd_sel_lost = true;
}

// What this client asks to be told of a window that is not its own, out of a drag and in one.
static void x11_dnd_watch_one(LinuxShell *s, X11ClipState *cs, xcb_window_t win, bool on) {
    uint32_t mask = on ? XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY : 0u;
    if (win == s->xroot && !s->no_key && s->xkb_rules_names != XCB_ATOM_NONE) mask |= XCB_EVENT_MASK_PROPERTY_CHANGE;
    for (uint32_t i = 0u; i < X11_CLIP_INCR_SLOTS; i++) {
        if (cs->incr[i].active && cs->incr[i].requestor == win) mask |= XCB_EVENT_MASK_PROPERTY_CHANGE;
    }
    xcb_change_window_attributes(s->xcb, win, XCB_CW_EVENT_MASK, &mask);
}

// The changes of every window come in one line with the pointer's events, so that what was under it
// when the button came up is known and not guessed. A window is watched before its children are asked
// for, so one that is made meanwhile is told. A level of the tree takes one round trip.
static bool x11_dnd_watch_add(X11ClipState *cs, xcb_window_t win) {
    if (cs->dnd_watched_len >= X11_DND_WATCH_MAX) return false;
    if (cs->dnd_watched_len == cs->dnd_watched_cap) {
        uint32_t cap = cs->dnd_watched_cap ? cs->dnd_watched_cap * 2u : 256u;
        xcb_window_t *grown = realloc(cs->dnd_watched, cap * sizeof(*grown));
        if (!grown) return false;
        cs->dnd_watched = grown;
        cs->dnd_watched_cap = cap;
    }
    cs->dnd_watched[cs->dnd_watched_len++] = win;
    return true;
}

static void x11_dnd_watch_tree(LinuxShell *s, X11ClipState *cs, xcb_window_t top) {
    uint32_t from = cs->dnd_watched_len;
    if (!x11_dnd_watch_add(cs, top)) return;
    while (from < cs->dnd_watched_len) {
        uint32_t end = cs->dnd_watched_len, n = end - from;
        xcb_query_tree_cookie_t *asks = malloc(n * sizeof(*asks));
        if (!asks) return;
        for (uint32_t i = 0u; i < n; i++) {
            x11_dnd_watch_one(s, cs, cs->dnd_watched[from + i], true);
            asks[i] = xcb_query_tree(s->xcb, cs->dnd_watched[from + i]);
            cs->dnd_watch_seq = asks[i].sequence;
        }
        for (uint32_t i = 0u; i < n; i++) {
            xcb_query_tree_reply_t *tr = xcb_query_tree_reply(s->xcb, asks[i], NULL);
            if (!tr) continue;
            const xcb_window_t *kids = xcb_query_tree_children(tr);
            int count = xcb_query_tree_children_length(tr);
            for (int k = 0; k < count; k++) if (kids[k] != s->xwin) (void)x11_dnd_watch_add(cs, kids[k]);
            free(tr);
        }
        free(asks);
        from = end;
    }
}

static void x11_dnd_unwatch(LinuxShell *s, X11ClipState *cs) {
    for (uint32_t i = 0u; i < cs->dnd_watched_len; i++) x11_dnd_watch_one(s, cs, cs->dnd_watched[i], false);
    cs->dnd_watched_len = 0u;
}

// Ends this window's own drag, wherever it went. The selection and the addresses go with it.
static void x11_dnd_finish_out(LinuxShell *s, X11ClipState *cs, uint8_t state) {
    xcb_ungrab_pointer(s->xcb, XCB_CURRENT_TIME);
    x11_dnd_give_selection(s, cs);
    pthread_mutex_lock(&g_x11_clip_mu);
    free(cs->dnd_out_list);
    free(cs->dnd_out_plain);
    cs->dnd_out_list = NULL;
    cs->dnd_out_plain = NULL;
    cs->dnd_out_list_len = 0u;
    cs->dnd_out_plain_len = 0u;
    cs->dnd_out_active = false;
    cs->dnd_out_state = state;
    pthread_mutex_unlock(&g_x11_clip_mu);
    cs->dnd_target = XCB_WINDOW_NONE;
    cs->dnd_deliver = XCB_WINDOW_NONE;
    cs->dnd_target_ok = false;
    cs->dnd_drop_waits = false;
    cs->dnd_status_wait = false;
    cs->dnd_pos_pending = false;
    cs->dnd_dropped = false;
    cs->dnd_drop_deadline_ns = 0uLL;
    cs->dnd_up = false;
    if (cs->dnd_own) { cs->dnd_phase = DND_NONE; cs->dnd_own = 0u; }
    x11_dnd_unwatch(s, cs);
    // The pointer is out of the window, and no event of its own says so.
    if (!cs->dnd_look_self) push_point(s, EV_MOVE, 0u, -1.0, -1.0);
    xcb_flush(s->xcb);
}

static void x11_dnd_cancel(LinuxShell *s, X11ClipState *cs) {
    // Once it was dropped the other program has it, and still has to read the addresses.
    if (cs->dnd_dropped) return;
    x11_dnd_leave_target(s, cs);
    x11_dnd_finish_out(s, cs, 3u);
}

// A window came, went or moved. Events come in order, so it was after the last motion or the release,
// and if it was before the windows were looked at, that look does not say what was there then.
static void x11_dnd_windows_changed(LinuxShell *s, X11ClipState *cs, uint32_t seq) {
    if (!cs->dnd_out_active || x11_seq_at_least(seq, cs->dnd_look_seq)) return;
    if (cs->dnd_up) x11_dnd_cancel(s, cs);
    else cs->dnd_seen_bad = true;
}

// Whether the look found what the event says was under the pointer: this window, or a window of the
// screen. The server decided it at that very moment, shapes and all.
static bool x11_dnd_as_told(const LinuxShell *s, const X11ClipState *cs, xcb_window_t event, xcb_window_t child) {
    if (event == s->xwin) return cs->dnd_look_self;
    // In a window that was not watched yet, what it had inside then is not known.
    return !cs->dnd_look_self && cs->dnd_look_top == child && x11_seq_at_least(cs->dnd_event_seq, cs->dnd_watch_seq);
}

static void x11_dnd_motion(
    LinuxShell *s, X11ClipState *cs, int16_t rx, int16_t ry, xcb_timestamp_t time,
    xcb_window_t event, xcb_window_t child
) {
    cs->dnd_root_x = rx;
    cs->dnd_root_y = ry;
    bool copy = x11_dnd_copy_held(s, cs);
    cs->dnd_out_copy = copy ? 1u : 0u;
    bool self = false;
    uint32_t ver = 0u;
    xcb_window_t deliver = XCB_WINDOW_NONE;
    xcb_window_t tgt = x11_dnd_find_target(s, cs, rx, ry, &self, &deliver, &ver);
    float wx = 0.0f, wy = 0.0f;
    cs->dnd_seen = self ? s->xwin : tgt;
    cs->dnd_seen_bad = event != XCB_WINDOW_NONE && !x11_dnd_as_told(s, cs, event, child);
    if (self) {
        x11_dnd_inside(s, rx, ry, &wx, &wy);
        if (cs->dnd_target != XCB_WINDOW_NONE) x11_dnd_leave_target(s, cs);
        cs->dnd_phase = DND_OVER;
        cs->dnd_own = 1u;
        cs->dnd_action = copy ? 1u : 2u;
        cs->dnd_x = wx;
        cs->dnd_y = wy;
        cs->dnd_fresh = 0u;
        return;
    }
    if (cs->dnd_phase == DND_OVER && cs->dnd_own) cs->dnd_phase = DND_NONE;
    cs->dnd_own = 0u;
    cs->dnd_out_taken = 1u;
    if (tgt == XCB_WINDOW_NONE) {
        if (cs->dnd_target != XCB_WINDOW_NONE) x11_dnd_leave_target(s, cs);
        return;
    }
    if (tgt != cs->dnd_target) {
        if (cs->dnd_target != XCB_WINDOW_NONE) x11_dnd_leave_target(s, cs);
        x11_dnd_enter_target(s, cs, tgt, deliver, ver);
        x11_dnd_send_position(s, cs, time);
    } else if (cs->dnd_status_wait) {
        cs->dnd_pos_pending = true;
    } else {
        x11_dnd_send_position(s, cs, time);
    }
}

// The drop goes out if the target takes it. If it does not it is asked a few times more, as some
// refuse until they have read what is offered, and then nothing is dropped.
static void x11_dnd_drop_now(LinuxShell *s, X11ClipState *cs) {
    if (!cs->dnd_target_ok) {
        uint64_t end = mono_ns() + X11_DND_REFUSE_NS;
        if (!cs->dnd_drop_waits) cs->dnd_asks = 0u;
        if (cs->dnd_asks == 0u) cs->dnd_drop_deadline_ns = end;
        cs->dnd_drop_waits = true;
        if (cs->dnd_asks < X11_DND_ASKS) {
            cs->dnd_asks++;
            x11_dnd_send_position(s, cs, XCB_CURRENT_TIME);
        }
        return;
    }
    cs->dnd_drop_waits = false;
    x11_dnd_send_to(s, cs->dnd_deliver, cs->dnd_target, cs->atom_xdnd_drop,
                    cs->dnd_visit, 0u, (uint32_t)cs->dnd_drop_time, 0u, 0u);
    cs->dnd_dropped = true;
    cs->dnd_drop_deadline_ns = mono_ns() + X11_DND_DROP_WAIT_NS;
}

static void x11_dnd_status(LinuxShell *s, X11ClipState *cs, const xcb_client_message_event_t *cm) {
    if (cm->format != 32u) return;
    x11_dnd_visit_owes(cs, cm->window, false);
    if (cs->dnd_target == XCB_WINDOW_NONE || cm->window != cs->dnd_visit) return;
    if ((xcb_window_t)cm->data.data32[0] != cs->dnd_target) return;
    // One may come without a position: GTK refuses until it has read what is offered, then takes it.
    if (cs->dnd_dropped) return;
    cs->dnd_status_wait = false;
    if (cs->dnd_drop_waits && mono_ns() >= cs->dnd_drop_deadline_ns) { x11_dnd_cancel(s, cs); return; }
    cs->dnd_target_ok = (cm->data.data32[1] & 1u) != 0u;
    if (cs->dnd_pos_pending) x11_dnd_send_position(s, cs, XCB_CURRENT_TIME);
    else if (cs->dnd_drop_waits) x11_dnd_drop_now(s, cs);
}

static void x11_dnd_finished(LinuxShell *s, X11ClipState *cs, const xcb_client_message_event_t *cm) {
    if (cm->format != 32u) return;
    if (cs->dnd_target == XCB_WINDOW_NONE || cm->window != cs->dnd_visit) return;
    if ((xcb_window_t)cm->data.data32[0] != cs->dnd_target) return;
    uint8_t state = (cm->data.data32[1] & 1u) != 0u ? 2u : 3u;
    cs->dnd_target = XCB_WINDOW_NONE;
    x11_dnd_finish_out(s, cs, state);
}

static void x11_dnd_release(
    LinuxShell *s, X11ClipState *cs, int16_t rx, int16_t ry, xcb_timestamp_t time,
    xcb_window_t event, xcb_window_t child
) {
    bool same = cs->dnd_root_x == rx && cs->dnd_root_y == ry;
    cs->dnd_root_x = rx;
    cs->dnd_root_y = ry;
    cs->dnd_out_copy = x11_dnd_copy_held(s, cs) ? 1u : 0u;
    cs->dnd_drop_time = time;
    cs->dnd_up_self = false;
    cs->dnd_up_version = 0u;
    cs->dnd_up_deliver = XCB_WINDOW_NONE;
    cs->dnd_up_target = x11_dnd_find_target(s, cs, rx, ry, &cs->dnd_up_self, &cs->dnd_up_deliver, &cs->dnd_up_version);
    xcb_window_t tgt = cs->dnd_up_target, place = cs->dnd_up_self ? s->xwin : tgt;
    if ((cs->dnd_target != XCB_WINDOW_NONE && tgt != cs->dnd_target)
        || !x11_dnd_as_told(s, cs, event, child) || cs->dnd_seen_bad || (same && place != cs->dnd_seen)) {
        // A window came up or went away since: where it is dropped is not what was seen, so nothing
        // is moved.
        x11_dnd_cancel(s, cs);
        return;
    }
    // What changed between the release and that look is in the queue already: it is read first.
    cs->dnd_up = true;
}

// The queue is read and the windows are those of the release: the files go where they were let go.
static void x11_dnd_let_go(LinuxShell *s, X11ClipState *cs) {
    int16_t rx = cs->dnd_root_x, ry = cs->dnd_root_y;
    xcb_window_t tgt = cs->dnd_up_target;
    xcb_timestamp_t time = cs->dnd_drop_time;
    cs->dnd_up = false;
    float wx = 0.0f, wy = 0.0f;
    if (cs->dnd_up_self) {
        x11_dnd_inside(s, rx, ry, &wx, &wy);
        xcb_ungrab_pointer(s->xcb, XCB_CURRENT_TIME);
        cs->dnd_phase = DND_DROPPED;
        cs->dnd_own = 1u;
        cs->dnd_action = cs->dnd_out_copy ? 1u : 2u;
        cs->dnd_x = wx;
        cs->dnd_y = wy;
        cs->dnd_fresh = 0u;
        xcb_flush(s->xcb);
        return;
    }
    if (cs->dnd_target == XCB_WINDOW_NONE && tgt != XCB_WINDOW_NONE) {
        x11_dnd_enter_target(s, cs, tgt, cs->dnd_up_deliver, cs->dnd_up_version);
        x11_dnd_send_position(s, cs, time);
    }
    if (cs->dnd_target == XCB_WINDOW_NONE) {
        x11_dnd_finish_out(s, cs, 3u);
        return;
    }
    xcb_ungrab_pointer(s->xcb, XCB_CURRENT_TIME);
    cs->dnd_out_taken = 1u;
    // The target drops where it was last told, so it hears the place and the action first.
    if (!cs->dnd_sent || cs->dnd_sent_x != rx || cs->dnd_sent_y != ry || cs->dnd_sent_copy != cs->dnd_out_copy) {
        // One at a time: the answer still due is about the place before, and does not count for this one.
        if (cs->dnd_status_wait) cs->dnd_pos_pending = true;
        else x11_dnd_send_position(s, cs, time);
    }
    if (cs->dnd_status_wait || cs->dnd_pos_pending) {
        cs->dnd_drop_waits = true;
        cs->dnd_asks = 0u;
        cs->dnd_drop_deadline_ns = mono_ns() + X11_DND_DROP_WAIT_NS;
        xcb_flush(s->xcb);
        return;
    }
    x11_dnd_drop_now(s, cs);
}

// Ctrl may change without motion; a lost grab or an answer that never comes also ends the drag.
static void x11_dnd_poll(LinuxShell *s, X11ClipState *cs) {
    if (!cs->dnd_out_active) return;
    uint64_t now = mono_ns();
    bool copy = x11_dnd_copy_held(s, cs);
    if (!cs->dnd_dropped && !cs->dnd_drop_waits && (copy ? 1u : 0u) != cs->dnd_out_copy) {
        cs->dnd_out_copy = copy ? 1u : 0u;
        if (cs->dnd_target != XCB_WINDOW_NONE) {
            if (cs->dnd_status_wait) cs->dnd_pos_pending = true;
            else x11_dnd_send_position(s, cs, XCB_CURRENT_TIME);
        } else if (cs->dnd_own) {
            cs->dnd_action = copy ? 1u : 2u;
        }
    }
    if (cs->dnd_dropped) {
        if (now >= cs->dnd_drop_deadline_ns) {
            uint8_t st = cs->dnd_out_version >= 5u ? 3u : 2u;
            cs->dnd_target = XCB_WINDOW_NONE;
            x11_dnd_finish_out(s, cs, st);
        }
        return;
    }
    if (cs->dnd_drop_waits) {
        if (now >= cs->dnd_drop_deadline_ns) x11_dnd_cancel(s, cs);
        return;
    }
    // An answer that is late is waited for and not asked for again: with two questions out, the
    // answer to the first would pass for one to the last.
    if (cs->dnd_own && cs->dnd_phase == DND_DROPPED) return;
    if (now >= cs->dnd_check_ns) {
        cs->dnd_check_ns = now + X11_DND_CHECK_NS;
        xcb_query_pointer_reply_t *qp = xcb_query_pointer_reply(
            s->xcb, xcb_query_pointer(s->xcb, s->xwin), NULL);
        if (qp) {
            bool down = (qp->mask & XCB_BUTTON_MASK_1) != 0u;
            int16_t rx = qp->root_x, ry = qp->root_y;
            free(qp);
            // The last look was not to be trusted, and a pointer that is still gives no other.
            if (down && cs->dnd_seen_bad) x11_dnd_motion(s, cs, rx, ry, XCB_CURRENT_TIME, XCB_WINDOW_NONE, XCB_WINDOW_NONE);
            // Its release may be in the queue: only if it is not there by the next check is it lost.
            if (!down && cs->dnd_gone) { x11_dnd_cancel(s, cs); return; }
            cs->dnd_gone = !down;
        }
    }
}

// --- The target side -------------------------------------------------------------------------

static void x11_dnd_clear_target(X11ClipState *cs) {
    free(cs->dnd_uris);
    cs->dnd_uris = NULL;
    cs->dnd_uris_len = 0u;
    cs->dnd_source = XCB_WINDOW_NONE;
    cs->dnd_version = 0u;
    cs->dnd_phase = DND_NONE;
    cs->dnd_own = 0u;
    cs->dnd_fresh = 0u;
    cs->dnd_accepted = 0u;
    cs->dnd_said = 0u;
    cs->dnd_ok = 0u;
    cs->dnd_copy = 0u;
    cs->dnd_need_read = false;
    cs->dnd_time = 0u;
    cs->dnd_action = 0u;
    cs->dnd_x = 0.0f;
    cs->dnd_y = 0.0f;
}

// Another window of this process is the source: its list is already here, so nothing is asked.
static uint8_t *x11_dnd_peer_list(const LinuxShell *s, xcb_window_t win, size_t *len_out) {
    uint8_t *copy = NULL;
    *len_out = 0u;
    if (win == XCB_WINDOW_NONE) return NULL;
    pthread_mutex_lock(&g_x11_clip_mu);
    for (uint32_t i = 0u; i < UI_MAX_WINDOWS; i++) {
        const X11ClipState *pcs = &g_x11_clip[i];
        const LinuxShell *peer = pcs->owner;
        if (!peer || peer == s || atomic_load_explicit(&peer->dead, memory_order_acquire) ||
            pcs->dnd_visit != win || !pcs->dnd_out_active || !pcs->dnd_out_list) continue;
        copy = malloc(pcs->dnd_out_list_len);
        if (copy) {
            memcpy(copy, pcs->dnd_out_list, pcs->dnd_out_list_len);
            *len_out = pcs->dnd_out_list_len;
        }
        break;
    }
    pthread_mutex_unlock(&g_x11_clip_mu);
    return copy;
}

static void x11_dnd_read_uris(LinuxShell *s, X11ClipState *cs, xcb_timestamp_t time) {
    if (!cs->dnd_need_read || cs->dnd_source == XCB_WINDOW_NONE) return;
    size_t len = 0u;
    xcb_window_t from = cs->dnd_source;
    uint8_t *got = x11_dnd_peer_list(s, from, &len);
    if (!got) got = x11_clip_take_target(s, cs, cs->atom_xdnd_selection, cs->atom_uri_list, time, &len);
    // It may have gone away while it was being read.
    if (!got || len == 0u || cs->dnd_source != from) { free(got); return; }
    free(cs->dnd_uris);
    cs->dnd_uris = got;
    cs->dnd_uris_len = len;
    cs->dnd_need_read = false;
    cs->dnd_fresh = 1u;
}

static void x11_dnd_send_status(LinuxShell *s, X11ClipState *cs) {
    if (cs->dnd_source == XCB_WINDOW_NONE) return;
    uint32_t flags = cs->dnd_ok ? 1u : 0u;
    // The action the source proposed, which is copy for anything that is not move.
    uint32_t action = cs->dnd_ok
        ? (cs->dnd_action == 2u ? cs->atom_xdnd_action_move : cs->atom_xdnd_action_copy)
        : 0u;
    x11_dnd_send(s, cs->dnd_source, cs->atom_xdnd_status, s->xwin, flags, 0u, 0u, action);
}

static void x11_dnd_enter(LinuxShell *s, X11ClipState *cs, const xcb_client_message_event_t *cm) {
    if (cm->format != 32u) return;
    const uint32_t *d = cm->data.data32;
    xcb_window_t src = (xcb_window_t)d[0];
    if (src == XCB_WINDOW_NONE || src == s->xwin) return;
    if (cs->dnd_phase != DND_NONE) x11_dnd_clear_target(cs);
    uint32_t ver = (d[1] >> 24) & 0xffu;
    if (ver == 0u) ver = 1u;
    if (ver > 5u) ver = 5u;
    bool has_uri = false;
    if ((d[1] & 1u) != 0u) {
        if (cs->atom_xdnd_type_list == XCB_ATOM_NONE) return;
        xcb_get_property_reply_t *r = xcb_get_property_reply(
            s->xcb, xcb_get_property(s->xcb, 0, src, cs->atom_xdnd_type_list, XCB_ATOM_ATOM, 0u, X11_DND_MAX_TYPES), NULL);
        if (!r) return;
        bool ok = r->format == 32u && r->bytes_after == 0u;
        if (ok) {
            const uint32_t *atoms = (const uint32_t *)xcb_get_property_value(r);
            int n = xcb_get_property_value_length(r) / 4;
            for (int i = 0; i < n; i++) {
                if (atoms[i] == cs->atom_uri_list) { has_uri = true; break; }
            }
        }
        free(r);
    } else {
        for (uint32_t i = 2u; i < 5u; i++) {
            if ((xcb_atom_t)d[i] == cs->atom_uri_list) has_uri = true;
        }
    }
    if (!has_uri) return;
    cs->dnd_source = src;
    cs->dnd_version = (uint8_t)ver;
    cs->dnd_phase = DND_OVER;
    cs->dnd_own = 0u;
    cs->dnd_need_read = true;
    cs->dnd_action = 0u;
    cs->dnd_fresh = 0u;
    x11_dnd_read_uris(s, cs, XCB_CURRENT_TIME);
}

static void x11_dnd_position(LinuxShell *s, X11ClipState *cs, const xcb_client_message_event_t *cm) {
    if (cm->format != 32u) return;
    const uint32_t *d = cm->data.data32;
    if (cs->dnd_source == XCB_WINDOW_NONE || (xcb_window_t)d[0] != cs->dnd_source) return;
    int16_t rx = (int16_t)(d[2] >> 16);
    int16_t ry = (int16_t)(d[2] & 0xffffu);
    xcb_translate_coordinates_reply_t *tr = xcb_translate_coordinates_reply(
        s->xcb, xcb_translate_coordinates(s->xcb, s->xroot, s->xwin, rx, ry), NULL);
    if (tr) {
        float es = effective_scale(s);
        cs->dnd_x = (float)tr->dst_x / es;
        cs->dnd_y = (float)tr->dst_y / es;
        free(tr);
    }
    cs->dnd_time = (xcb_timestamp_t)d[3];
    cs->dnd_action = (xcb_atom_t)d[4] == cs->atom_xdnd_action_move ? 2u : 1u;
    if (cs->dnd_need_read) x11_dnd_read_uris(s, cs, cs->dnd_time);
    x11_dnd_send_status(s, cs);
}

static void x11_dnd_leave(LinuxShell *s, X11ClipState *cs, const xcb_client_message_event_t *cm) {
    (void)s;
    if (cm->format != 32u) return;
    if (cs->dnd_source == XCB_WINDOW_NONE || (xcb_window_t)cm->data.data32[0] != cs->dnd_source) return;
    x11_dnd_clear_target(cs);
}

static void x11_dnd_drop(LinuxShell *s, X11ClipState *cs, const xcb_client_message_event_t *cm) {
    if (cm->format != 32u) return;
    if (cs->dnd_source == XCB_WINDOW_NONE || (xcb_window_t)cm->data.data32[0] != cs->dnd_source) return;
    cs->dnd_time = (xcb_timestamp_t)cm->data.data32[2];
    if (cs->dnd_need_read) x11_dnd_read_uris(s, cs, cs->dnd_time);
    cs->dnd_phase = DND_DROPPED;
}

// --- What the app asks of this backend -------------------------------------------------------

UI_LINUX_INTERNAL uint32_t x11_clip_drag_start(
    LinuxShell *s, const uint8_t *list, uint64_t list_len, const uint8_t *plain, uint64_t plain_len
) {
    if (!s || s->dead || s->kind != UI_SURFACE_XCB || !s->xcb || !s->xwin) return 0u;
    if (!list || list_len == 0u || list_len > X11_CLIP_MAX || plain_len > X11_CLIP_MAX) return 0u;
    X11ClipState *cs = x11_clip_find(s);
    if (!cs || cs->dnd_out_active || cs->atom_xdnd_selection == XCB_ATOM_NONE) return 0u;
    // The press may already be followed by its release in the queue: then nothing is dragged.
    xcb_query_pointer_reply_t *qp0 = xcb_query_pointer_reply(
        s->xcb, xcb_query_pointer(s->xcb, s->xwin), NULL);
    bool held = qp0 && (qp0->mask & XCB_BUTTON_MASK_1) != 0u;
    free(qp0);
    if (!held) return 2u;
    uint8_t *l = malloc((size_t)list_len);
    uint8_t *p = plain && plain_len > 0u ? malloc((size_t)plain_len) : NULL;
    if (!l || (plain_len > 0u && !p)) { free(l); free(p); return 0u; }
    memcpy(l, list, (size_t)list_len);
    if (p) memcpy(p, plain, (size_t)plain_len);
    // Taken with the time of the press or motion that started it, so giving it up later cannot
    // take a selection that another program has taken since.
    cs->dnd_sel_time = cs->dnd_event_time;
    cs->dnd_sel_lost = false;
    xcb_set_selection_owner(s->xcb, s->xwin, cs->atom_xdnd_selection, cs->dnd_sel_time);
    xcb_flush(s->xcb);
    xcb_get_selection_owner_reply_t *own = xcb_get_selection_owner_reply(
        s->xcb, xcb_get_selection_owner(s->xcb, cs->atom_xdnd_selection), NULL);
    bool owns = own && own->owner == s->xwin;
    free(own);
    if (!owns) { free(l); free(p); return 0u; }
    uint16_t mask = XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_POINTER_MOTION;
    xcb_cursor_t cursor = XCB_CURSOR_NONE;
    if (x11_set_cursor(s, UI_CURSOR_POINTER)) cursor = s->x11_cursors[UI_CURSOR_POINTER];
    // For the root, with this window's events still its own: so each event says what was under the
    // pointer then, this window or one of the screen.
    xcb_grab_pointer_cookie_t grab = xcb_grab_pointer(
        s->xcb, 1, s->xroot, mask, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC,
        XCB_WINDOW_NONE, cursor, XCB_CURRENT_TIME);
    cs->dnd_grab_seq = grab.sequence;
    xcb_grab_pointer_reply_t *g = xcb_grab_pointer_reply(s->xcb, grab, NULL);
    bool grabbed = g && g->status == XCB_GRAB_STATUS_SUCCESS;
    free(g);
    if (!grabbed) {
        x11_dnd_give_selection(s, cs);
        xcb_flush(s->xcb);
        free(l);
        free(p);
        return 0u;
    }
    bool copy = x11_dnd_copy_held(s, cs);
    pthread_mutex_lock(&g_x11_clip_mu);
    cs->dnd_out_list = l;
    cs->dnd_out_list_len = (size_t)list_len;
    cs->dnd_out_plain = p;
    cs->dnd_out_plain_len = p ? (size_t)plain_len : 0u;
    cs->dnd_out_active = true;
    cs->dnd_out_state = 1u;
    cs->dnd_out_taken = 0u;
    cs->dnd_out_copy = copy ? 1u : 0u;
    pthread_mutex_unlock(&g_x11_clip_mu);
    cs->dnd_target = XCB_WINDOW_NONE;
    cs->dnd_deliver = XCB_WINDOW_NONE;
    cs->dnd_target_ok = false;
    cs->dnd_drop_waits = false;
    cs->dnd_status_wait = false;
    cs->dnd_pos_pending = false;
    cs->dnd_dropped = false;
    cs->dnd_sent = false;
    cs->dnd_drop_deadline_ns = 0uLL;
    cs->dnd_seen = s->xwin;
    cs->dnd_seen_bad = false;
    cs->dnd_up = false;
    cs->dnd_gone = false;
    x11_dnd_watch_tree(s, cs, s->xroot);
    cs->dnd_phase = DND_OVER;
    cs->dnd_own = 1u;
    cs->dnd_action = copy ? 1u : 2u;
    cs->dnd_fresh = 0u;
    cs->dnd_source = XCB_WINDOW_NONE;
    cs->dnd_check_ns = mono_ns() + X11_DND_CHECK_NS;
    xcb_query_pointer_reply_t *qp = xcb_query_pointer_reply(
        s->xcb, xcb_query_pointer(s->xcb, s->xwin), NULL);
    bool down = qp && (qp->mask & XCB_BUTTON_MASK_1) != 0u;
    int16_t rx = qp ? qp->root_x : 0, ry = qp ? qp->root_y : 0;
    free(qp);
    if (!down) {
        // It was let go before the grab: the click is the app's, and nothing is dragged. The
        // release is still in the queue, or was already given to the app, and reaches it.
        xcb_ungrab_pointer(s->xcb, XCB_CURRENT_TIME);
        x11_dnd_unwatch(s, cs);
        x11_dnd_give_selection(s, cs);
        pthread_mutex_lock(&g_x11_clip_mu);
        free(cs->dnd_out_list);
        free(cs->dnd_out_plain);
        cs->dnd_out_list = NULL;
        cs->dnd_out_plain = NULL;
        cs->dnd_out_list_len = 0u;
        cs->dnd_out_plain_len = 0u;
        cs->dnd_out_active = false;
        cs->dnd_out_state = 0u;
        pthread_mutex_unlock(&g_x11_clip_mu);
        cs->dnd_own = 0u;
        cs->dnd_phase = DND_NONE;
        xcb_flush(s->xcb);
        return 2u;
    }
    x11_dnd_motion(s, cs, rx, ry, XCB_CURRENT_TIME, XCB_WINDOW_NONE, XCB_WINDOW_NONE);
    xcb_flush(s->xcb);
    return 1u;
}

UI_LINUX_INTERNAL uint32_t x11_clip_drag_state(LinuxShell *s, BloodDragLook *out, uint8_t *uris, uint64_t cap) {
    if (!out) return 0u;
    memset(out, 0, sizeof(*out));
    if (!s || s->dead || s->kind != UI_SURFACE_XCB) return 0u;
    X11ClipState *cs = x11_clip_find(s);
    if (!cs) return 0u;
    x11_dnd_poll(s, cs);
    out->phase = cs->dnd_phase;
    out->own = cs->dnd_own;
    out->action = cs->dnd_action;
    out->fresh = cs->dnd_fresh;
    out->x = cs->dnd_x;
    out->y = cs->dnd_y;
    if (cs->dnd_fresh) {
        if (cs->dnd_uris_len == 0u) {
            cs->dnd_fresh = 0u;
        } else if (!uris || (uint64_t)cs->dnd_uris_len > cap) {
            out->fresh = 2u;
        } else {
            memcpy(uris, cs->dnd_uris, cs->dnd_uris_len);
            out->len = (uint64_t)cs->dnd_uris_len;
            cs->dnd_fresh = 0u;
        }
    }
    return 1u;
}

UI_LINUX_INTERNAL uint32_t x11_clip_drag_answer(LinuxShell *s, uint32_t ok, uint32_t copy) {
    if (!s || s->dead || s->kind != UI_SURFACE_XCB) return 0u;
    X11ClipState *cs = x11_clip_find(s);
    if (!cs) return 0u;
    uint8_t okb = ok ? 1u : 0u;
    uint8_t copyb = copy ? 1u : 0u;
    if (cs->dnd_phase == DND_OVER && cs->dnd_own) {
        cs->dnd_ok = okb;
        cs->dnd_copy = copyb;
        return 1u;
    }
    if (cs->dnd_source == XCB_WINDOW_NONE || cs->dnd_phase != DND_OVER) return 0u;
    if (cs->dnd_said != 0u && cs->dnd_ok == okb && cs->dnd_copy == copyb) return 1u;
    cs->dnd_said = 1u;
    cs->dnd_ok = okb;
    cs->dnd_copy = copyb;
    x11_dnd_send_status(s, cs);
    return 1u;
}

UI_LINUX_INTERNAL uint32_t x11_clip_drag_done(LinuxShell *s, uint32_t took) {
    if (!s || s->dead || s->kind != UI_SURFACE_XCB) return 0u;
    X11ClipState *cs = x11_clip_find(s);
    if (!cs) return 0u;
    if (cs->dnd_own) {
        uint8_t st = took ? 2u : 3u;
        cs->dnd_phase = DND_NONE;
        cs->dnd_own = 0u;
        x11_dnd_finish_out(s, cs, st);
        return 1u;
    }
    if (cs->dnd_source == XCB_WINDOW_NONE) return 0u;
    if (cs->dnd_version >= 5u && cs->atom_xdnd_finished != XCB_ATOM_NONE) {
        uint32_t flags = took && cs->dnd_ok ? 1u : 0u;
        uint32_t action = took
            ? (cs->dnd_action == 2u ? cs->atom_xdnd_action_move : cs->atom_xdnd_action_copy)
            : 0u;
        x11_dnd_send(s, cs->dnd_source, cs->atom_xdnd_finished, s->xwin, flags, action, 0u, 0u);
    }
    x11_dnd_clear_target(cs);
    xcb_flush(s->xcb);
    return 1u;
}

UI_LINUX_INTERNAL uint32_t x11_clip_drag_out(LinuxShell *s) {
    if (!s || s->dead || s->kind != UI_SURFACE_XCB) return 0u;
    X11ClipState *cs = x11_clip_find(s);
    if (!cs) return 0u;
    uint32_t st = cs->dnd_out_state;
    if (st >= 2u) cs->dnd_out_state = 0u;
    else if (st == 1u && cs->dnd_out_taken == 0u) st = 0u;
    return st;
}

UI_LINUX_INTERNAL void teardown_x11(LinuxShell *s) {
    x11_clip_release(s);
    free(s->x11_syms);
    s->x11_syms = NULL;
    s->x11_has_xkb = false;
    s->x11_mods_valid = false;
    s->x11_mods_dirty = false;
    s->x11_xkb_ev = 0u;
    s->x11_xkb_core_dev = 0u;
    s->x11_xkb_raw_mods = 0u;
    s->x11_last_mods = 0u;
    s->xkb_rules_names = XCB_ATOM_NONE;
    s->x11_min_kc = 0u;
    s->x11_max_kc = 0u;
    s->x11_syms_per_kc = 0u;
    s->x11_mod_num_lock = 0u;
    s->x11_mod_mode_switch = 0u;
    s->x11_mod_level3 = 0u;
    s->x11_mod_level5 = 0u;
    s->x11_xkb_mod_num = 0u;
    s->x11_xkb_mod_level3 = 0u;
    s->x11_xkb_mod_level5 = 0u;
    s->x11_mod_preserve = 0u;
    s->x11_lock_mode = 0u;
    s->x11_lock_map_empty = false;
    s->x11_xkb_shifted_caps_only = false;
    memset(s->x11_mod_kc_bits, 0, sizeof(s->x11_mod_kc_bits));
    free(s->x11_xkb_names);
    s->x11_xkb_names = NULL;
    s->x11_xkb_names_len = 0u;
    if (s->xkb_st) { xkb_state_unref(s->xkb_st); s->xkb_st = NULL; }
    if (s->xkb_map) { xkb_keymap_unref(s->xkb_map); s->xkb_map = NULL; }
    if (s->xcb) {
        for (uint32_t i = 0u; i <= UI_CURSOR_RESIZE_NS; i++) {
            if (s->x11_cursors[i] != XCB_CURSOR_NONE) xcb_free_cursor(s->xcb, s->x11_cursors[i]);
        }
        if (s->x11_cursor_font != (xcb_font_t)XCB_NONE) xcb_close_font(s->xcb, s->x11_cursor_font);
        if (s->xwin) { xcb_destroy_window(s->xcb, s->xwin); s->xwin = 0; }
        if (s->x11_argb_colormap) xcb_free_colormap(s->xcb, s->x11_argb_colormap);
        xcb_disconnect(s->xcb);
        s->xcb = NULL;
    }
    memset(s->x11_cursors, 0, sizeof(s->x11_cursors));
    s->x11_cursor_font = (xcb_font_t)XCB_NONE;
    s->x11_cursor_font_failed = false;
    s->wm_state = XCB_ATOM_NONE;
    s->net_sticky = XCB_ATOM_NONE;
    s->x11_withdraw_deadline_ns = 0uLL;
    s->x11_withdraw_seq = 0u;
    s->x11_map_seq = 0u;
    s->x11_above_mode = X11_ABOVE_DEFAULT;
    s->x11_withdraw_state = X11_WITHDRAW_IDLE;
    s->xroot0 = XCB_WINDOW_NONE;
    s->x11_env_scale = 0.0f;
    s->x11_w_px = 0u;
    s->x11_h_px = 0u;
    s->x11_mapped = false;
    s->x11_acked_full = false;
    if (s->kind == UI_SURFACE_XCB) s->cur_kind = UI_CURSOR_DEFAULT;
}

UI_LINUX_INTERNAL void x11_wait(LinuxShell *s, uint64_t host, int timeout) {
    if (s->x11_withdraw_state == X11_WITHDRAW_SHOW_PENDING) {
        int rem = ms_until(s->x11_withdraw_deadline_ns, mono_ns());
        if (timeout < 0 || rem < timeout) timeout = rem;
    }
    // The graphics driver reads this connection from a thread of its own, and may take an event off it
    // just before the wait, which then does not see it. A drop cannot be left for that long.
    const X11ClipState *cs = x11_clip_find(s);
    if (cs && cs->dnd_out_active && (timeout < 0 || timeout > X11_DND_WAIT_MS)) timeout = X11_DND_WAIT_MS;
    struct pollfd display = { .fd = xcb_get_file_descriptor(s->xcb), .events = POLLIN };
    // A closed X server hangs its connection up and never sends another event.
    if (ui_linux_poll_fds(s, host, &display, timeout) > 0 &&
        (display.revents & (POLLHUP | POLLERR | POLLNVAL))) shell_die(s);
}

UI_LINUX_INTERNAL void x11_set_visible(LinuxShell *s) {
    if (!s || s->dead || !s->xcb || !s->xwin) return;
    bool managed = !(s->no_key || s->is_overlay);
    if (!ui_shell_core_is_visible(&s->core)) {
        s->x11_mapped = false;
        s->x11_acked_full = false;
        if (managed && s->x11_withdraw_state != X11_WITHDRAW_IDLE) {
            // Already withdrawing: cancel any deferred remap without resending unmap.
            s->x11_withdraw_state = X11_WITHDRAW_PENDING;
            s->x11_withdraw_deadline_ns = 0uLL;
            return;
        }
        xcb_void_cookie_t uc = xcb_unmap_window(s->xcb, s->xwin);
        // ICCCM 4.1.4: withdraw via synthetic UnmapNotify so an already-iconified window leaves
        // IconicState instead of treating UnmapWindow as a no-op.
        if (managed && s->xroot != XCB_WINDOW_NONE) {
            union { xcb_unmap_notify_event_t un; char raw[32]; } ev;
            memset(&ev, 0, sizeof(ev));
            ev.un.response_type = XCB_UNMAP_NOTIFY;
            ev.un.event = s->xroot;
            ev.un.window = s->xwin;
            xcb_send_event(s->xcb, 0, s->xroot,
                           XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT
                           | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                           ev.raw);
            if (s->wm_state != XCB_ATOM_NONE) {
                s->x11_withdraw_state = X11_WITHDRAW_PENDING;
                s->x11_withdraw_seq = (uint32_t)uc.sequence;
                s->x11_withdraw_deadline_ns = 0uLL;
            }
        }
        xcb_flush(s->xcb);
        return;
    }
    if (managed && s->x11_withdraw_state != X11_WITHDRAW_IDLE) {
        // ICCCM 4.1.4: wait until the WM deletes WM_STATE or sets WithdrawnState before
        // rewriting _NET_WM_STATE and remapping; probe once in case it already finished.
        if (s->wm_state == XCB_ATOM_NONE || x11_wm_state_withdrawn(s)) {
            s->x11_withdraw_state = X11_WITHDRAW_SHOW_PENDING;
            x11_finish_withdraw(s);
        } else if (!s->dead) {
            if (s->x11_withdraw_state == X11_WITHDRAW_PENDING) {
                s->x11_withdraw_state = X11_WITHDRAW_SHOW_PENDING;
                s->x11_withdraw_deadline_ns = mono_ns() + X11_WITHDRAW_TIMEOUT_NS;
            } else if (mono_ns() >= s->x11_withdraw_deadline_ns) {
                x11_finish_withdraw(s);
            }
        }
        return;
    }
    x11_map_with_state(s);
}

UI_LINUX_INTERNAL uint64_t x11_set_window_level(LinuxShell *s, uint64_t level) {
    if (!s->xcb || s->net_state == XCB_ATOM_NONE || s->net_above == XCB_ATOM_NONE) return 0u;
    bool above = level >= UI_WINDOW_LEVEL_FLOATING;
    s->x11_above_mode = above ? X11_ABOVE_ON : X11_ABOVE_OFF;
    x11_send_net_wm_state(s, above ? 1u : 0u, s->net_above);
    xcb_flush(s->xcb);
    return 1u;
}

UI_LINUX_INTERNAL void x11_set_title(LinuxShell *s) {
    if (!s || !s->xcb || !s->xwin) return;
    uint32_t tlen = (uint32_t)strlen(s->title);
    xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, tlen, s->title);
    xcb_atom_t net_wm_name = intern(s->xcb, "_NET_WM_NAME");
    xcb_atom_t utf8_str = intern(s->xcb, "UTF8_STRING");
    if (net_wm_name != XCB_ATOM_NONE && utf8_str != XCB_ATOM_NONE) {
        xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, net_wm_name, utf8_str, 8, tlen, s->title);
    }
    xcb_flush(s->xcb);
}

UI_LINUX_INTERNAL uint64_t x11_toggle_fullscreen(LinuxShell *s) {
    if (!s->xcb || s->dead) return 0;
    // A mapped window leaves its last WM-observed state so a refused request can be retried,
    // matching Wayland; a hidden, withdrawing, or pre-map window flips the desired state.
    // Explicit _NET_WM_STATE_ADD (1) / _NET_WM_STATE_REMOVE (0) avoids inverting on races.
    bool can_send = x11_can_sync_wm_state(s)
        && s->net_state != XCB_ATOM_NONE && s->net_full != XCB_ATOM_NONE;
    s->fullscreen = (s->x11_mapped && can_send) ? !s->x11_acked_full : !s->fullscreen;
    if (can_send) {
        x11_send_net_wm_state(s, s->fullscreen ? 1u : 0u, s->net_full);
        xcb_flush(s->xcb);
    }
    return 1;
}

// Core X11 "cursor" font glyph indices (<X11/cursorfont.h> XC_*; mask is glyph + 1),
// kept inline so builds only require libxcb without Xlib headers.
static uint16_t x11_cursor_glyph(uint32_t kind) {
    switch (kind) {
        case UI_CURSOR_POINTER:   return 60u;  // XC_hand2
        case UI_CURSOR_TEXT:      return 152u; // XC_xterm
        case UI_CURSOR_RESIZE_EW: return 108u; // XC_sb_h_double_arrow
        case UI_CURSOR_RESIZE_NS: return 116u; // XC_sb_v_double_arrow
        default:                  return 0u;
    }
}

_Static_assert(XCB_CURSOR_NONE == 0 && XCB_NONE == 0 && UI_CURSOR_DEFAULT == 0u,
               "X11 cursor state relies on zero-init");

static bool x11_cursor_check(LinuxShell *s, xcb_void_cookie_t cookie) {
    xcb_generic_error_t *err = xcb_request_check(s->xcb, cookie);
    bool ok = (err == NULL);
    free(err);
    if (xcb_connection_has_error(s->xcb)) { shell_die(s); return false; }
    return ok;
}

static bool x11_cursor_valid_xid(LinuxShell *s, uint32_t xid) {
    if (xid != (uint32_t)XCB_NONE && xid != UINT32_MAX) return true;
    if (xcb_connection_has_error(s->xcb)) shell_die(s);
    return false;
}

UI_LINUX_INTERNAL uint64_t x11_set_cursor(LinuxShell *s, uint32_t kind) {
    if (!s || s->dead || !s->xcb || !s->xwin || kind > UI_CURSOR_RESIZE_NS) return 0uLL;
    if (xcb_connection_has_error(s->xcb)) { shell_die(s); return 0uLL; }
    if (s->cur_kind == kind) return 1uLL;
    xcb_cursor_t cid = XCB_CURSOR_NONE;
    if (kind != UI_CURSOR_DEFAULT) {
        cid = s->x11_cursors[kind];
        if (cid == XCB_CURSOR_NONE) {
            uint16_t glyph = x11_cursor_glyph(kind);
            if (glyph == 0u) return 0uLL;
            if (s->x11_cursor_font == (xcb_font_t)XCB_NONE) {
                if (s->x11_cursor_font_failed) return 0uLL;
                xcb_font_t font = xcb_generate_id(s->xcb);
                if (!x11_cursor_valid_xid(s, font)) return 0uLL;
                if (!x11_cursor_check(s, xcb_open_font_checked(s->xcb, font, 6u, "cursor"))) {
                    if (!s->dead) s->x11_cursor_font_failed = true;
                    return 0uLL;
                }
                s->x11_cursor_font = font;
            }
            xcb_cursor_t created = xcb_generate_id(s->xcb);
            if (!x11_cursor_valid_xid(s, created)) return 0uLL;
            if (!x11_cursor_check(s, xcb_create_glyph_cursor_checked(
                s->xcb, created, s->x11_cursor_font, s->x11_cursor_font,
                glyph, (uint16_t)(glyph + 1u),
                0u, 0u, 0u, 0xFFFFu, 0xFFFFu, 0xFFFFu
            ))) return 0uLL;
            s->x11_cursors[kind] = created;
            cid = created;
        }
    }
    uint32_t val = cid;
    if (!x11_cursor_check(s, xcb_change_window_attributes_checked(s->xcb, s->xwin, XCB_CW_CURSOR, &val))) {
        return 0uLL;
    }
    s->cur_kind = kind;
    return 1uLL;
}

UI_LINUX_INTERNAL uint64_t fill_x11_display(LinuxShell *s, bool at_pointer, UiDisplayMetrics *out) {
    if (!s->xcb || xcb_connection_has_error(s->xcb) || s->xscr_w == 0 || s->xscr_h == 0) return 0u;
    int32_t px = 0;
    int32_t py = 0;
    if (at_pointer) {
        xcb_query_pointer_reply_t *qp = xcb_query_pointer_reply(s->xcb, xcb_query_pointer(s->xcb, s->xroot), NULL);
        if (qp) {
            px = qp->root_x;
            py = qp->root_y;
            free(qp);
        }
    }
    if (!at_pointer && s->xwin) {
        xcb_get_geometry_reply_t *gr = xcb_get_geometry_reply(s->xcb, xcb_get_geometry(s->xcb, s->xwin), NULL);
        if (gr) {
            int16_t cx = (int16_t)(gr->width / 2u);
            int16_t cy = (int16_t)(gr->height / 2u);
            free(gr);
            xcb_translate_coordinates_reply_t *tr = xcb_translate_coordinates_reply(
                s->xcb, xcb_translate_coordinates(s->xcb, s->xwin, s->xroot, cx, cy), NULL);
            if (tr) {
                px = tr->dst_x;
                py = tr->dst_y;
                free(tr);
            }
        }
    }
    int32_t fx = 0, fy = 0;
    int32_t fw = (int32_t)s->xscr_w, fh = (int32_t)s->xscr_h;
    bool primary = true;
    (void)px; (void)py;
#if UI_LINUX_HAS_XRANDR
    xcb_randr_get_screen_resources_current_reply_t *sr = xcb_randr_get_screen_resources_current_reply(
        s->xcb, xcb_randr_get_screen_resources_current(s->xcb, s->xroot), NULL);
    if (sr) {
        xcb_randr_output_t prim_out = 0;
        xcb_randr_get_output_primary_reply_t *pr = xcb_randr_get_output_primary_reply(
            s->xcb, xcb_randr_get_output_primary(s->xcb, s->xroot), NULL);
        if (pr) { prim_out = pr->output; free(pr); }
        xcb_randr_crtc_t *crtcs = xcb_randr_get_screen_resources_current_crtcs(sr);
        int nc = xcb_randr_get_screen_resources_current_crtcs_length(sr);
        bool matched = false;
        for (int i = 0; i < nc; i++) {
            xcb_randr_get_crtc_info_reply_t *ci = xcb_randr_get_crtc_info_reply(
                s->xcb, xcb_randr_get_crtc_info(s->xcb, crtcs[i], sr->config_timestamp), NULL);
            if (!ci) continue;
            if (ci->width > 0 && ci->height > 0 &&
                px >= ci->x && px < (int32_t)ci->x + (int32_t)ci->width &&
                py >= ci->y && py < (int32_t)ci->y + (int32_t)ci->height) {
                fx = ci->x;
                fy = ci->y;
                fw = (int32_t)ci->width;
                fh = (int32_t)ci->height;
                primary = false;
                xcb_randr_output_t *outs = xcb_randr_get_crtc_info_outputs(ci);
                int no = xcb_randr_get_crtc_info_outputs_length(ci);
                for (int j = 0; j < no; j++) {
                    if (prim_out != 0 && outs[j] == prim_out) { primary = true; break; }
                }
                if (prim_out == 0 && i == 0) primary = true;
                matched = true;
            }
            free(ci);
            if (matched) break;
        }
        free(sr);
    }
#endif
    int32_t vx = fx, vy = fy, vw = fw, vh = fh;
    if (s->net_workarea != XCB_ATOM_NONE) {
        xcb_get_property_reply_t *wr = xcb_get_property_reply(
            s->xcb, xcb_get_property(s->xcb, 0, s->xroot, s->net_workarea, XCB_ATOM_CARDINAL, 0, 4), NULL);
        if (wr && xcb_get_property_value_length(wr) >= 16) {
            const uint32_t *wa = (const uint32_t *)xcb_get_property_value(wr);
            int64_t wx0 = (int64_t)wa[0], wy0 = (int64_t)wa[1];
            int64_t wx1 = wx0 + (int64_t)wa[2], wy1 = wy0 + (int64_t)wa[3];
            int64_t fx0 = (int64_t)fx, fy0 = (int64_t)fy;
            int64_t fx1 = fx0 + (int64_t)fw, fy1 = fy0 + (int64_t)fh;
            int64_t ix0 = wx0 > fx0 ? wx0 : fx0;
            int64_t iy0 = wy0 > fy0 ? wy0 : fy0;
            int64_t ix1 = wx1 < fx1 ? wx1 : fx1;
            int64_t iy1 = wy1 < fy1 ? wy1 : fy1;
            if (ix1 > ix0 && iy1 > iy0) {
                vx = (int32_t)ix0; vy = (int32_t)iy0; vw = (int32_t)(ix1 - ix0); vh = (int32_t)(iy1 - iy0);
            }
        }
        free(wr);
    }
    float sc = s->scale > 0.0f ? s->scale : 1.0f;
    memset(out, 0, sizeof(*out));
    out->frame = (blood_f32x4){ (float)fx / sc, (float)fy / sc, (float)fw / sc, (float)fh / sc };
    out->visible = (blood_f32x4){ (float)vx / sc, (float)vy / sc, (float)vw / sc, (float)vh / sc };
    out->safe_insets = (blood_f32x4){ 0.0f, 0.0f, 0.0f, 0.0f };
    out->scale = sc;
    out->flags = UI_DISPLAY_TOP_LEFT_ORIGIN | (primary ? UI_DISPLAY_IS_PRIMARY : 0u);
    return 1u;
}

#else
typedef int ui_linux_x11_stub_t;
#endif
