// Client decorations for ordinary Wayland windows. Synchronized subsurfaces keep
// the title and resize grips outside the file view and its input coordinates.
enum { BAR_HEIGHT = 36, BUTTON_WIDTH = 40, GRIP = 6 };
enum { BAR, LEFT_GRIP, RIGHT_GRIP, BOTTOM_GRIP, FRAME_PARTS };
enum { NO_BUTTON, CLOSE_BUTTON, MAX_BUTTON, MIN_BUTTON };

typedef struct {
    struct wl_surface *surface;
    struct wl_subsurface *sub;
    struct wl_buffer *buffer;
    int x, y;
} FramePart;

typedef struct {
    struct wl_subcompositor *manager;
    FramePart parts[FRAME_PARTS];
    FramePart *focus;
    int width, height, scale, x, y, pressed, hover;
    float text_scale;
    uint32_t cursor;
    bool geometry, pending_client, client, pending_max, maximized, dirty;
    uint32_t normal_w, normal_h;
} WindowFrame;

static void frame_clear(WindowFrame *f) {
    for (int i = 0; i < FRAME_PARTS; i++) {
        FramePart *p = &f->parts[i];
        if (p->buffer) wl_buffer_destroy(p->buffer);
        if (p->sub) wl_subsurface_destroy(p->sub);
        if (p->surface) wl_surface_destroy(p->surface);
        *p = (FramePart){0};
    }
    f->focus = NULL;
    f->pressed = f->hover = f->width = 0;
    f->text_scale = 0.0f;
}

static int frame_button(const WindowFrame *f) {
    if (f->x < 0 || f->x >= f->width || f->y < -BAR_HEIGHT || f->y >= 0) return NO_BUTTON;
    int button = 1 + (f->width - 1 - f->x) / BUTTON_WIDTH;
    return button <= MIN_BUTTON ? button : NO_BUTTON;
}

static uint32_t frame_edge(const WindowFrame *f) {
    if (f->maximized) return 0;
    bool side = f->x < 0 || f->x >= f->width;
    bool end = f->y < -BAR_HEIGHT || f->y >= f->height;
    if (!side && !end) return 0;
    uint32_t edge = f->x < GRIP ? XDG_TOPLEVEL_RESIZE_EDGE_LEFT :
                    f->x >= f->width - GRIP ? XDG_TOPLEVEL_RESIZE_EDGE_RIGHT : 0;
    if (f->y < -BAR_HEIGHT + GRIP) edge |= XDG_TOPLEVEL_RESIZE_EDGE_TOP;
    if (f->y >= f->height - GRIP) edge |= XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
    return edge;
}

static void frame_hover(LinuxShell *s, WindowFrame *f, int button) {
    if (button == f->hover) return;
    f->hover = button;
    f->dirty = true;
    ui_linux_request_repaint(s);
}

static uint32_t frame_cursor(uint32_t edge) {
    switch (edge) {
        case XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT:
        case XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE;
        case XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT:
        case XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE;
        case XDG_TOPLEVEL_RESIZE_EDGE_TOP:
        case XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE;
        case XDG_TOPLEVEL_RESIZE_EDGE_LEFT:
        case XDG_TOPLEVEL_RESIZE_EDGE_RIGHT: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE;
        default: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    }
}

static void frame_motion(LinuxShell *s, WindowFrame *f, wl_fixed_t x, wl_fixed_t y) {
    f->x = f->focus->x + wl_fixed_to_int(x);
    f->y = f->focus->y + wl_fixed_to_int(y);
    frame_hover(s, f, frame_button(f));
    uint32_t cursor = frame_cursor(frame_edge(f));
    if (s->cur_dev && f->cursor != cursor) {
        wp_cursor_shape_device_v1_set_shape(s->cur_dev, s->ptr_serial, cursor);
        f->cursor = cursor;
    }
}

static void frame_click(LinuxShell *s, WindowFrame *f, uint32_t serial, uint32_t button, bool down) {
    if (!s->xdg_top || !s->wl_seat) return;
    if (button == 0x111 && down)
        xdg_toplevel_show_window_menu(s->xdg_top, s->wl_seat, serial, f->x, f->y);
    if (button != 0x110) return;
    if (down) {
        f->pressed = frame_button(f);
        uint32_t edge = frame_edge(f);
        if (edge) xdg_toplevel_resize(s->xdg_top, s->wl_seat, serial, edge);
        else if (!f->pressed) xdg_toplevel_move(s->xdg_top, s->wl_seat, serial);
        return;
    }
    int pressed = f->pressed;
    f->pressed = NO_BUTTON;
    if (pressed != frame_button(f)) return;
    if (pressed == CLOSE_BUTTON) ui_linux_push(s, (HostEvent){ .kind = EV_QUIT, .t_ns = mono_ns() });
    if (pressed == MIN_BUTTON) xdg_toplevel_set_minimized(s->xdg_top);
    if (pressed == MAX_BUTTON) {
        if (f->maximized) xdg_toplevel_unset_maximized(s->xdg_top);
        else xdg_toplevel_set_maximized(s->xdg_top);
    }
}

// Use the same shaped glyphs, fallback fonts and ellipsis as the file view.
static void frame_title(LinuxShell *s, uint32_t *pixels, int width, int height, float text_scale, bool light) {
    UiText *text = ui_gpu_text(s->gpu);
    const uint8_t *atlas = ui_text_atlas(text);
    int bs = s->wl_buffer_scale > 0 ? s->wl_buffer_scale : 1;
    int end = width - (3 * BUTTON_WIDTH + 12) * bs;
    if (!atlas || end <= 16 * bs) return;
    // The shared UiText shapes at `text_scale` (wl_render_scale * ui_scale), while this decoration
    // buffer has `bs` pixels per surface unit; scale the request so glyphs land at exact `bs` px.
    float ts = isfinite(text_scale) && text_scale > 0.0f ? text_scale : 1.0f;
    float k = (float)bs / ts;
    uint32_t sm = (uint32_t)lroundf(13.0f * 64.0f * k);
    if (sm < 64u) sm = 64u;
    if (sm > 65535u) sm = 65535u;
    TextRun run = { .rect = { 12.0f * k, ((float)height / (float)bs - 22.0f) * 0.5f * k,
                              ((float)end / (float)bs - 12.0f) * k, 22.0f * k },
        .size_milli = (uint16_t)sm, .byte_len = (uint32_t)strlen(s->title), .rgba = {255,255,255,255} };
    GlyphInst glyphs[256];
    ClipRect clip;
    uint32_t clips = 0;
    uint32_t n = ui_text_shape(text, &run, 1, (const uint8_t *)s->title, run.byte_len, false,
                               glyphs, 0, 256, &clip, &clips, 1, 0);
    const uint8_t *color_atlas = ui_text_color_atlas(text);
    for (uint32_t i = 0; i < n; i++) {
        GlyphInst g = glyphs[i];
        bool is_color = g.color[3] < 0.0f;
        int dim = (int)(is_color ? UI_COLOR_ATLAS_DIM : UI_ATLAS_DIM);
        if (is_color && !color_atlas) continue;
        int u = (int)(g.uv_pos[0] * dim), v = (int)(g.uv_pos[1] * dim);
        if (u < 0 || v < 0) continue;
        for (int y = 0; y < g.size[1] && v + y < dim; y++) {
            int py = (int)g.pos[1] + y;
            if (py < 0 || py >= height) continue;
            for (int x = 0; x < g.size[0] && u + x < dim; x++) {
                int px = (int)g.pos[0] + x;
                if (px < 0 || px >= end) continue;
                if (is_color) {
                    const uint8_t *src = color_atlas + ((size_t)(v + y) * UI_COLOR_ATLAS_DIM + (size_t)(u + x)) * 4u;
                    if (!src[3]) continue;
                    uint32_t dst = pixels[py * width + px], inv = 255u - src[3];
                    uint32_t b = src[0] + ((dst & 0xffu) * inv + 127u) / 255u;
                    uint32_t gc = src[1] + (((dst >> 8) & 0xffu) * inv + 127u) / 255u;
                    uint32_t r = src[2] + (((dst >> 16) & 0xffu) * inv + 127u) / 255u;
                    pixels[py * width + px] = 0xff000000u | ((r > 255u ? 255u : r) << 16) | ((gc > 255u ? 255u : gc) << 8) | (b > 255u ? 255u : b);
                } else {
                    int a = atlas[(v + y) * UI_ATLAS_DIM + u + x];
                    if (a) pixels[py * width + px] = 0xff000000u | (light ? 245 - a * 220 / 255 : 18 + a * 224 / 255) * 0x10101u;
                }
            }
        }
    }
}

static void frame_paint(LinuxShell *s, WindowFrame *f, uint32_t *pixels, int stride, float scale) {
    bool light = strstr(g_title_colors, "explorer-light.colors") != NULL;
    uint32_t bg = light ? 0xfff6f4f2 : 0xff131211, fg = light ? 0xff171412 : 0xfff2f2f2;
    int bs = f->scale;
    for (int y = 0; y < BAR_HEIGHT; y++) {
        for (int x = 0; x < f->width; x++) {
            int right = f->width - 1 - x, button = 1 + right / BUTTON_WIDTH;
            int dx = right % BUTTON_WIDTH - BUTTON_WIDTH / 2, dy = y - BAR_HEIGHT / 2;
            uint32_t color = bg, ink = fg;
            if (button == f->hover) {
                color = light ? 0xffe6e2de : 0xff373432;
                if (button == CLOSE_BUTTON) { color = 0xffc8102e; ink = 0xffffffff; }
            }
            if (button == CLOSE_BUTTON && abs(dx) <= 5 && abs(abs(dx) - abs(dy)) <= 1) color = ink;
            if (button == MIN_BUTTON && abs(dx) <= 5 && dy == 3) color = ink;
            if (button == MAX_BUTTON) {
                if (f->maximized) {
                    if ((dx >= -5 && dx <= 3 && (dy == -3 || dy == 5)) ||
                        (dy >= -3 && dy <= 5 && (dx == -5 || dx == 3)) ||
                        (dy == -5 && dx >= -3 && dx <= 5) || (dx == 5 && dy >= -5 && dy <= 3)) color = ink;
                } else if (abs(dx) <= 5 && abs(dy) <= 5 && (abs(dx) == 5 || abs(dy) == 5)) color = ink;
            }
            for (int j = 0; j < bs; j++) for (int i = 0; i < bs; i++)
                pixels[(y * bs + j) * stride + x * bs + i] = color;
        }
    }
    frame_title(s, pixels, stride, BAR_HEIGHT * bs, scale, light);
}

// Keep the buffer alive through the parent commit. Never repaint storage
// still in use by the compositor.
static bool frame_part(LinuxShell *s, WindowFrame *f, struct wl_shm_pool *pool, int part,
                       int x, int y, int w, int h, int offset, int scale) {
    FramePart *p = &f->parts[part];
    if (!p->surface) {
        p->surface = wl_compositor_create_surface(s->wl_comp);
        if (!p->surface) return false;
        p->sub = wl_subcompositor_get_subsurface(f->manager, p->surface, s->wl_surf);
        if (!p->sub) return false;
    }
    struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, offset, w * scale, h * scale,
                                                         w * scale * 4, WL_SHM_FORMAT_ARGB8888);
    if (!buffer) return false;
    p->x = x;
    p->y = y;
    wl_subsurface_set_position(p->sub, x, y);
    if (s->wl_comp_ver >= 3) wl_surface_set_buffer_scale(p->surface, scale);
    wl_surface_attach(p->surface, buffer, 0, 0);
    wl_surface_damage(p->surface, 0, 0, w, h);
    wl_surface_commit(p->surface);
    if (p->buffer) wl_buffer_destroy(p->buffer);
    p->buffer = buffer;
    return true;
}

static void frame_sync(LinuxShell *s, WindowFrame *f, struct wl_shm *shm) {
    bool visible = f->client && !s->acked_full;
    if (!visible && !f->geometry) return;
    uint32_t gw, gh;
    float scale;
    ui_linux_wayland_gpu_dims(s, effective_scale(s), &gw, &gh, &scale);
    int bs = s->wl_buffer_scale > 0 ? s->wl_buffer_scale : 1;
    float text_scale = ui_text_scale(ui_gpu_text(s->gpu));
    int w = (int)lroundf(gw * scale) / bs, h = (int)lroundf(gh * scale) / bs;
    if (w < 1 || h < 1 || w > 16384 || h > 16384) return;
    if (!visible) {
        if (f->width) frame_clear(f);
        // Explicit geometry persists, including when leaving client decoration.
        xdg_surface_set_window_geometry(s->xdg_surf, 0, 0, w, h);
        return;
    }
    if (!f->dirty && f->width == w && f->height == h && f->scale == bs && f->text_scale == text_scale) return;
    if (f->maximized && f->parts[LEFT_GRIP].surface) frame_clear(f);
    f->width = w;
    f->height = h;
    f->scale = bs;
    f->text_scale = text_scale;
    int grip = f->maximized ? 0 : GRIP;
    int title_bytes = 4 * w * (BAR_HEIGHT + grip) * bs * bs;
    // The three invisible grips share the same zero-filled tail.
    int bytes = title_bytes + 4 * grip * (w + h + BAR_HEIGHT + 3 * grip);
    int fd = memfd_create("window-frame", 1u);
    struct wl_shm_pool *pool = NULL;
    if (fd >= 0) {
        if (ftruncate(fd, bytes) == 0) {
            void *map = mmap(NULL, bytes, PROT_WRITE, MAP_SHARED, fd, 0);
            if (map != MAP_FAILED) {
                frame_paint(s, f, (uint32_t *)map + grip * w * bs * bs, w * bs, text_scale);
                munmap(map, bytes);
                pool = wl_shm_create_pool(shm, fd, bytes);
            }
        }
        close(fd);
    }
    bool ok = pool && frame_part(s, f, pool, BAR, 0, -BAR_HEIGHT - grip, w, BAR_HEIGHT + grip, 0, bs);
    if (ok && grip) {
        int top = -BAR_HEIGHT - grip;
        ok = frame_part(s, f, pool, LEFT_GRIP, -grip, top, grip, h - top, title_bytes, 1)
          && frame_part(s, f, pool, RIGHT_GRIP, w, top, grip, h - top, title_bytes, 1)
          && frame_part(s, f, pool, BOTTOM_GRIP, -grip, h, w + 2 * grip, grip, title_bytes, 1);
    }
    if (pool) wl_shm_pool_destroy(pool);
    if (!ok) { frame_clear(f); return; }
    xdg_surface_set_window_geometry(s->xdg_surf, 0, -BAR_HEIGHT, w, h + BAR_HEIGHT);
    f->geometry = true;
    f->dirty = false;
}
