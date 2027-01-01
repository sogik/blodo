// HarfBuzz + FreeType + Fontconfig text for ui on Linux (pkg/ui/linux/text_linux.c): TextRuns
// shaped into 32-byte GlyphInst against one R8 2048x2048 atlas in 4 subpixel bins, the same
// instances, clip rects and layout rules metal_mac.m makes with CoreText (single lines centred on
// their rect with an ellipsis when they overflow it, and runs taller than 2.2 lines wrapped at
// 1.0 times the face's line height with no paragraph spacing).
#define _POSIX_C_SOURCE 200809L
#include "ui_linux.h"
#include "../ui_ime.h"
#include "../ui_clips.h"
#if UI_LINUX_HAS_TEXT
UI_LINUX_DEP_LIB("harfbuzz");
UI_LINUX_DEP_LIB("fontconfig");
UI_LINUX_DEP_LIB("freetype");
#if UI_LINUX_HAS_BIDI
UI_LINUX_DEP_LIB("fribidi");
#include <fribidi/fribidi.h>
#endif
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fontconfig/fontconfig.h>
#include "fc_linux.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H
#include <hb.h>
#include <hb-ft.h>
#include "chain_linux.h"
#include "hb_linux.h"

#define FONT_CACHE   96u
// The glyph map is open-addressed; GLYPH_BITS sizes it, a power of two.
#define GLYPH_BITS   14u
#define GLYPH_CAP    (1u << GLYPH_BITS)
#define SHAPE_INIT_CAP 4096u
#define SHAPE_CACHE_SETS       128u
#define SHAPE_CACHE_WAYS       4u
#define SHAPE_CACHE_CAP        (SHAPE_CACHE_SETS * SHAPE_CACHE_WAYS)
#define SHAPE_CACHE_MAX_BYTES  512u
#define SHAPE_CACHE_MAX_GLYPHS 256u
_Static_assert((SHAPE_CACHE_SETS & (SHAPE_CACHE_SETS - 1u)) == 0u, "SHAPE_CACHE_SETS must be power of two");
_Static_assert(SHAPE_CACHE_MAX_GLYPHS <= SHAPE_INIT_CAP, "SHAPE_CACHE_MAX_GLYPHS must fit SHAPE_INIT_CAP");
#define PATH_CAP     1024u
// Largest glyph that fits an empty atlas with its 1 px border under `shelf + dim + 1 < UI_ATLAS_DIM`,
// so an oversized glyph is cached empty instead of triggering an atlas_full reset every frame.
#define GLYPH_MAX_PX        (UI_ATLAS_DIM - 3u)
#define COLOR_GLYPH_MAX_PX  (UI_COLOR_ATLAS_DIM - 3u)
// Above 128 px, keep one raster per glyph instead of four subpixel bins (matches metal_mac.m).
#define GLYPH_SINGLE_BIN_PX 128u
// The faces of the chain take the slots after the last registrable one.
#define CHAIN_SLOT UI_FACE_SLOTS

// Where a face slot's glyphs come from: a font file and the face inside it.
typedef struct {
    char path[PATH_CAP];
    int  index;
    bool set;
} FaceFile;

// One face at one pixel size. key is (slot << 16) | (pixel size in quarter pixels).
typedef struct {
    uint32_t   key;
    FT_Face    ft;
    hb_font_t *hb;
    float      ascent_px;
    float      descent_px;
    float      line_px;
    float      cap_px;
    // Below 1 for a face of bitmaps, which are drawn that much smaller.
    float      shrink;
    uint64_t   last_use;
    bool       is_color;
    bool       used;
} SizedFont;

typedef struct {
    uint64_t key;
    uint16_t x, y, w, h;
    int16_t  bx, by;
    bool     color;
    bool     used;
} GlyphEntry;

typedef UiShaped Shaped;

// One cached shaped run: keyed by (font_key, byte_len, bytes[0..byte_len]).
// `buf` holds a single allocation: `glyph_count` `Shaped` records followed by `byte_len` UTF-8 bytes.
typedef struct {
    uint64_t hash;
    uint64_t last_use;
    uint32_t font_key;
    uint32_t byte_len;
    uint32_t glyph_count;
    float    width_px;
    void    *buf;
    bool     used;
} ShapeEntry;

static inline const Shaped *shape_entry_glyphs(const ShapeEntry *e) {
    return (const Shaped *)e->buf;
}

static inline const uint8_t *shape_entry_bytes(const ShapeEntry *e) {
    return (const uint8_t *)e->buf + (size_t)e->glyph_count * sizeof(Shaped);
}

struct UiText {
    FT_Library   ft;
    float        scale;
    FaceFile     faces[UI_FACE_SLOTS];
    bool         sys_probed[UI_FACE_USER];
    bool         fc_ready;
    SizedFont    fonts[FONT_CACHE];
    uint64_t     clock;
    GlyphEntry   glyphs[GLYPH_CAP];
    uint8_t     *atlas;
    uint32_t     shelf_x, shelf_y, shelf_h;
    uint32_t     dirty_y0, dirty_y1;
    // Lazily allocated sRGB-premultiplied BGRA8 UI_COLOR_ATLAS_DIM^2 atlas for color emoji glyphs.
    uint8_t     *color_atlas;
    uint32_t     color_shelf_x, color_shelf_y, color_shelf_h;
    uint32_t     color_dirty_y0, color_dirty_y1;
    // Set when a glyph did not fit: ui_text_begin_frame starts the atlas over.
    bool         atlas_full;
    UiShaper     shaper;
    ShapeEntry   shapes[SHAPE_CACHE_CAP];
};

static float srgb_to_lin(uint8_t c) {
    float s = (float)c / 255.0f;
    return s <= 0.04045f ? s / 12.92f : powf((s + 0.055f) / 1.055f, 2.4f);
}

// The Fontconfig weight of system weight w (0 regular, 1 medium, 2 semibold, 3 bold).
static int fc_weight(uint32_t w) {
    return w == 0 ? FC_WEIGHT_REGULAR : (w == 1 ? FC_WEIGHT_MEDIUM : (w == 2 ? FC_WEIGHT_SEMIBOLD : FC_WEIGHT_BOLD));
}

static bool fc_find_family(const char *name, int weight, bool exact, FaceFile *out) {
    if (!ui_fc_find_family(name, weight, exact,
                           out->path, sizeof(out->path), &out->index, NULL)) {
        return false;
    }
    out->set = true;
    return true;
}

static void forget_glyphs(UiText *t) {
    memset(t->glyphs, 0, sizeof(t->glyphs));
    memset(t->atlas, 0, (size_t)UI_ATLAS_DIM * UI_ATLAS_DIM);
    t->shelf_x = 1; t->shelf_y = 1; t->shelf_h = 0;
    t->dirty_y0 = 0; t->dirty_y1 = UI_ATLAS_DIM;
    t->color_shelf_x = 1; t->color_shelf_y = 1; t->color_shelf_h = 0;
    if (t->color_atlas) {
        memset(t->color_atlas, 0, (size_t)UI_COLOR_ATLAS_DIM * UI_COLOR_ATLAS_DIM * 4u);
        t->color_dirty_y0 = 0; t->color_dirty_y1 = UI_COLOR_ATLAS_DIM;
    } else {
        t->color_dirty_y0 = UI_COLOR_ATLAS_DIM; t->color_dirty_y1 = 0;
    }
    t->atlas_full = false;
}

static void forget_shapes(UiText *t) {
    for (uint32_t i = 0; i < SHAPE_CACHE_CAP; i++) {
        free(t->shapes[i].buf);
    }
    memset(t->shapes, 0, sizeof(t->shapes));
}

static void drop_font(SizedFont *f) {
    if (f->hb) hb_font_destroy(f->hb);
    if (f->ft) FT_Done_Face(f->ft);
    memset(f, 0, sizeof(*f));
}

static bool ensure_sys_face(UiText *t, uint32_t slot) {
    if (slot >= UI_FACE_USER) return t->faces[slot].set;
    if (t->sys_probed[slot]) return t->faces[slot].set;
    t->sys_probed[slot] = true;
    if (!t->fc_ready) t->fc_ready = FcInit() != 0;
    if (!t->fc_ready) return false;
    if (slot < 4u) {
        fc_find_family("sans-serif", fc_weight(slot), false, &t->faces[slot]);
    } else if (slot == UI_FACE_MONO || slot == UI_FACE_TABULAR_MONO) {
        fc_find_family("monospace", FC_WEIGHT_REGULAR, false, &t->faces[slot]);
    } else if (slot == UI_FACE_LIGHT) {
        fc_find_family("sans-serif", FC_WEIGHT_LIGHT, false, &t->faces[slot]);
    }
    return t->faces[slot].set;
}

UiText *ui_text_create(float scale) {
    UiText *t = calloc(1, sizeof(UiText));
    if (!t) return NULL;
    t->atlas = calloc((size_t)UI_ATLAS_DIM * UI_ATLAS_DIM, 1);
    if (!t->atlas || !ui_shaper_init(&t->shaper) || FT_Init_FreeType(&t->ft) != 0) {
        ui_text_destroy(t);
        return NULL;
    }
    t->scale = (isfinite(scale) && scale >= 0.25f) ? scale : 1.0f;
    // Atlas starts zeroed from calloc; mark empty dirty span until first glyph rasterization.
    t->shelf_x = 1; t->shelf_y = 1; t->shelf_h = 0;
    t->dirty_y0 = UI_ATLAS_DIM; t->dirty_y1 = 0;
    t->atlas_full = false;
    return t;
}

void ui_text_destroy(UiText *t) {
    if (!t) return;
    for (uint32_t i = 0; i < FONT_CACHE; i++) {
        if (t->fonts[i].used) drop_font(&t->fonts[i]);
    }
    ui_shaper_release(&t->shaper);
    if (t->ft) FT_Done_FreeType(t->ft);
    free(t->color_atlas);
    free(t->atlas);
    forget_shapes(t);
    free(t);
}

void ui_text_set_scale(UiText *t, float scale) {
    if (!t || !isfinite(scale) || scale < 0.25f || scale == t->scale) return;
    // Faces are sized in pixels, and glyphs rasterized at the old scale would draw at the wrong size.
    t->scale = scale;
    for (uint32_t i = 0; i < FONT_CACHE; i++) {
        if (t->fonts[i].used) drop_font(&t->fonts[i]);
    }
    t->atlas_full = true;
    forget_shapes(t);
}

bool ui_text_begin_frame(UiText *t) {
    if (!t || !t->atlas_full) return false;
    forget_glyphs(t);
    return true;
}

bool ui_text_register_face(UiText *t, uint32_t face, const uint8_t *spec, uint64_t spec_len, uint32_t weight) {
    if (!t || face < UI_FACE_USER || face >= UI_FACE_SLOTS || !spec || spec_len == 0 || spec_len >= PATH_CAP) return false;
    if (memchr(spec, 0, (size_t)spec_len) != NULL) return false;
    char name[PATH_CAP];
    memcpy(name, spec, (size_t)spec_len);
    name[spec_len] = 0;
    FaceFile found = { .set = false };
    if (memchr(name, '/', (size_t)spec_len)) {
        // A spec with a slash is a font file; it counts only when FreeType opens a face in it.
        FT_Face probe = NULL;
        if (FT_New_Face(t->ft, name, 0, &probe) == 0) {
            FT_Done_Face(probe);
            snprintf(found.path, sizeof(found.path), "%s", name);
            found.set = true;
        }
    } else {
        if (!t->fc_ready) t->fc_ready = FcInit() != 0;
        int w = fc_weight(weight > 3 ? 3 : weight);
        if (t->fc_ready && ui_fc_resolve_name(name, w, found.path, sizeof(found.path), &found.index, NULL)) {
            found.set = true;
        }
    }
    // Whatever the slot held before, no glyph or sized face made from it is used again.
    for (uint32_t i = 0; i < FONT_CACHE; i++) {
        if (t->fonts[i].used && (t->fonts[i].key >> 16) == face) drop_font(&t->fonts[i]);
    }
    if (t->shelf_x > 1u || t->shelf_y > 1u) {
        t->atlas_full = true;
        forget_shapes(t);
    }
    t->faces[face] = found;
    return found.set;
}

// Slot 'slot' at 'size_milli', made on first use and kept in a small LRU; a slot nobody filled
// is the regular sans, and those from CHAIN_SLOT on are the chain's.
static SizedFont *get_font(UiText *t, uint32_t slot, uint16_t size_milli) {
    // A zero size is the invalid/non-positive sentinel: draw nothing, never clamp up to 6 pt.
    if (!t || size_milli == 0u) return NULL;
    float pt = (float)size_milli / 64.0f;
    if (pt < 6.0f) pt = 6.0f;
    float q4 = roundf(pt * t->scale * 4.0f);
    uint32_t px_q4 = q4 < 24.0f ? 24u : (q4 > 65535.0f ? 65535u : (uint32_t)q4);
    const char *path;
    int index;
    if (slot >= CHAIN_SLOT) {
        const UiChainFile *cf = ui_chain_file(slot - CHAIN_SLOT);
        if (!cf) return NULL;
        path = cf->path;
        index = cf->index;
    } else {
        if (slot < UI_FACE_USER) (void)ensure_sys_face(t, slot);
        if (!t->faces[slot].set) {
            slot = 0;
            if (!ensure_sys_face(t, 0)) return NULL;
        }
        path = t->faces[slot].path;
        index = t->faces[slot].index;
    }
    uint32_t key = (slot << 16) | px_q4;
    uint32_t free_ix = FONT_CACHE, cold = FONT_CACHE;
    for (uint32_t i = 0; i < FONT_CACHE; i++) {
        SizedFont *f = &t->fonts[i];
        if (f->used && f->key == key) {
            f->last_use = ++t->clock;
            return f;
        }
        if (!f->used) {
            if (free_ix == FONT_CACHE) free_ix = i;
        } else if (cold == FONT_CACHE || f->last_use < t->fonts[cold].last_use) {
            cold = i;
        }
    }
    // Evicting a sized face leaves the atlas alone: a raster stays keyed by slot, size and glyph,
    // and the face made again for that key is the same face.
    SizedFont *f = &t->fonts[free_ix < FONT_CACHE ? free_ix : cold];
    if (f->used) drop_font(f);
    FT_Face face = NULL;
    float shrink = 1.0f;
    if (FT_New_Face(t->ft, path, index, &face) != 0) return NULL;
    // A face of colour bitmaps (Noto Color Emoji and the like) rasterizes into the BGRA8 atlas.
    bool is_color = FT_HAS_COLOR(face) != 0;
    if (!ui_chain_size(face, px_q4, &shrink)) {
        FT_Done_Face(face);
        return NULL;
    }
    hb_font_t *hb = hb_ft_font_create_referenced(face);
    if (!hb) {
        FT_Done_Face(face);
        return NULL;
    }
    if (is_color) hb_ft_font_set_load_flags(hb, FT_LOAD_COLOR | FT_LOAD_DEFAULT);
    f->key = key;
    f->ft = face;
    f->hb = hb;
    f->shrink = shrink;
    f->is_color = is_color;
    f->ascent_px = (float)face->size->metrics.ascender / 64.0f;
    f->descent_px = -(float)face->size->metrics.descender / 64.0f;
    f->line_px = fmaxf((float)face->size->metrics.height / 64.0f, f->ascent_px + f->descent_px);
    float cap_px = 0.0f;
    if (FT_IS_SCALABLE(face)) {
        const TT_OS2 *os2 = (const TT_OS2 *)FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
        if (os2 && os2->version >= 2u && os2->version != 0xFFFFu && os2->sCapHeight > 0 && face->units_per_EM > 0u) {
            cap_px = (float)FT_MulFix(os2->sCapHeight, face->size->metrics.y_scale) / 64.0f;
        }
        if (!(cap_px > 0.0f)) {
            FT_UInt h_gid = FT_Get_Char_Index(face, 'H');
            FT_Int32 h_flags = is_color ? (FT_LOAD_COLOR | FT_LOAD_DEFAULT) : (FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT);
            if (h_gid != 0u && FT_Load_Glyph(face, h_gid, h_flags) == 0) {
                if (face->glyph->metrics.horiBearingY > 0) {
                    cap_px = (float)face->glyph->metrics.horiBearingY / 64.0f;
                } else if (face->glyph->metrics.height > 0) {
                    cap_px = (float)face->glyph->metrics.height / 64.0f;
                }
            }
        }
    }
    f->cap_px = cap_px > 0.0f ? cap_px : 0.0f;
    f->last_use = ++t->clock;
    f->used = true;
    return f;
}

// Copies or area-averages a FreeType sRGB-premultiplied BGRA8 bitmap into t->color_atlas at
// (ax, ay) of size dw x dh with no temporary heap allocation, clamping B, G, R <= A.
static void blit_bgra_scaled(
    uint8_t *dst_atlas, uint32_t ax, uint32_t ay, uint32_t dw, uint32_t dh,
    const FT_Bitmap *bm, size_t stride
) {
    uint32_t sw = bm->width, sh = bm->rows;
    if (dw == sw && dh == sh) {
        for (uint32_t y = 0; y < dh; y++) {
            size_t srow = (size_t)(bm->pitch >= 0 ? y : sh - 1u - y) * stride;
            const uint8_t *src = bm->buffer + srow;
            uint8_t *dst = dst_atlas + ((size_t)(ay + y) * UI_COLOR_ATLAS_DIM + ax) * 4u;
            for (uint32_t x = 0; x < dw; x++) {
                uint8_t a = src[x * 4u + 3u];
                dst[x * 4u + 0u] = src[x * 4u + 0u] > a ? a : src[x * 4u + 0u];
                dst[x * 4u + 1u] = src[x * 4u + 1u] > a ? a : src[x * 4u + 1u];
                dst[x * 4u + 2u] = src[x * 4u + 2u] > a ? a : src[x * 4u + 2u];
                dst[x * 4u + 3u] = a;
            }
        }
        return;
    }
    float rx = (float)sw / (float)dw;
    float ry = (float)sh / (float)dh;
    for (uint32_t y = 0; y < dh; y++) {
        float sy0 = (float)y * ry;
        float sy1 = fminf((float)(y + 1u) * ry, (float)sh);
        uint32_t iy0 = (uint32_t)floorf(sy0);
        uint32_t iy1 = (uint32_t)ceilf(sy1);
        if (iy1 > sh) iy1 = sh;
        uint8_t *dst = dst_atlas + ((size_t)(ay + y) * UI_COLOR_ATLAS_DIM + ax) * 4u;
        for (uint32_t x = 0; x < dw; x++) {
            float sx0 = (float)x * rx;
            float sx1 = fminf((float)(x + 1u) * rx, (float)sw);
            uint32_t ix0 = (uint32_t)floorf(sx0);
            uint32_t ix1 = (uint32_t)ceilf(sx1);
            if (ix1 > sw) ix1 = sw;
            float acc_b = 0.0f, acc_g = 0.0f, acc_r = 0.0f, acc_a = 0.0f, area = 0.0f;
            for (uint32_t sy = iy0; sy < iy1; sy++) {
                float wy = fminf(sy1, (float)(sy + 1u)) - fmaxf(sy0, (float)sy);
                if (!(wy > 0.0f)) continue;
                size_t srow = (size_t)(bm->pitch >= 0 ? sy : sh - 1u - sy) * stride;
                const uint8_t *src = bm->buffer + srow;
                for (uint32_t sx = ix0; sx < ix1; sx++) {
                    float wx = fminf(sx1, (float)(sx + 1u)) - fmaxf(sx0, (float)sx);
                    if (!(wx > 0.0f)) continue;
                    float wt = wx * wy;
                    const uint8_t *p = src + (size_t)sx * 4u;
                    acc_b += (float)p[0] * wt;
                    acc_g += (float)p[1] * wt;
                    acc_r += (float)p[2] * wt;
                    acc_a += (float)p[3] * wt;
                    area += wt;
                }
            }
            if (!(area > 0.0f)) {
                dst[x * 4u + 0u] = 0u; dst[x * 4u + 1u] = 0u;
                dst[x * 4u + 2u] = 0u; dst[x * 4u + 3u] = 0u;
                continue;
            }
            float inv_a = 1.0f / area;
            uint32_t oa = (uint32_t)lroundf(fminf(fmaxf(acc_a * inv_a, 0.0f), 255.0f));
            uint32_t ob = (uint32_t)lroundf(fminf(fmaxf(acc_b * inv_a, 0.0f), (float)oa));
            uint32_t og = (uint32_t)lroundf(fminf(fmaxf(acc_g * inv_a, 0.0f), (float)oa));
            uint32_t or_ = (uint32_t)lroundf(fminf(fmaxf(acc_r * inv_a, 0.0f), (float)oa));
            dst[x * 4u + 0u] = (uint8_t)ob;
            dst[x * 4u + 1u] = (uint8_t)og;
            dst[x * 4u + 2u] = (uint8_t)or_;
            dst[x * 4u + 3u] = (uint8_t)oa;
        }
    }
}

static const GlyphEntry *raster(UiText *t, SizedFont *f, uint32_t gid, uint32_t subbin) {
    // slot and size 25 bits | glyph 24 | subpixel bin 2.
    uint64_t key = ((uint64_t)f->key << 26) | ((uint64_t)(gid & 0xFFFFFFu) << 2) | (uint64_t)(subbin & 3u);
    uint32_t home = (uint32_t)((key * 0x9E3779B97F4A7C15uLL) >> (64u - GLYPH_BITS));
    uint32_t ix = GLYPH_CAP;
    for (uint32_t probe = 0; probe < 64u; probe++) {
        uint32_t i = (home + probe) & (GLYPH_CAP - 1u);
        if (!t->glyphs[i].used) { ix = i; break; }
        if (t->glyphs[i].key == key) return &t->glyphs[i];
    }
    // 64 occupied probes is a saturated map, not a missing glyph: start over.
    if (ix == GLYPH_CAP) { t->atlas_full = true; return NULL; }
    GlyphEntry *e = &t->glyphs[ix];

    FT_Vector delta = { (FT_Pos)(subbin * 16u), 0 };
    // A colour bitmap is never subpixel-shifted: one raster serves every bin.
    if (!f->is_color) FT_Set_Transform(f->ft, NULL, &delta);
    FT_Int32 load_flags = f->is_color ? (FT_LOAD_COLOR | FT_LOAD_DEFAULT)
                                      : (FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT);
    FT_Error err = FT_Load_Glyph(f->ft, gid, load_flags);
    if (!err && f->ft->glyph->format != FT_GLYPH_FORMAT_BITMAP) {
        err = FT_Render_Glyph(f->ft->glyph, FT_RENDER_MODE_NORMAL);
    }
    if (!f->is_color) FT_Set_Transform(f->ft, NULL, NULL);
    const FT_Bitmap *bm = &f->ft->glyph->bitmap;
    uint32_t gw = err ? 0u : bm->width;
    uint32_t gh = err ? 0u : bm->rows;
    size_t stride = bm->pitch >= 0 ? (size_t)bm->pitch : (size_t)(-(ptrdiff_t)bm->pitch);
    FT_Int bl = err ? 0 : f->ft->glyph->bitmap_left;
    FT_Int bt = err ? 0 : f->ft->glyph->bitmap_top;
    if (!err && bm->pixel_mode == FT_PIXEL_MODE_BGRA) {
        // sRGB-premultiplied BGRA8 goes to the colour atlas, scaled by the strike's shrink.
        float sc = f->shrink;
        if (gw == 0u || gh == 0u || !bm->buffer || stride < (size_t)gw * 4u ||
            !isfinite(sc) || !(sc > 0.0f)) {
            *e = (GlyphEntry){ .key = key, .used = true };
            return e;
        }
        float fdw = roundf((float)gw * sc);
        float fdh = roundf((float)gh * sc);
        float fbl = roundf((float)bl * sc);
        float fbt = roundf((float)bt * sc);
        uint32_t dw = fdw < 1.0f ? 1u : (fdw > (float)COLOR_GLYPH_MAX_PX ? COLOR_GLYPH_MAX_PX + 1u : (uint32_t)fdw);
        uint32_t dh = fdh < 1.0f ? 1u : (fdh > (float)COLOR_GLYPH_MAX_PX ? COLOR_GLYPH_MAX_PX + 1u : (uint32_t)fdh);
        if (dw > COLOR_GLYPH_MAX_PX || dh > COLOR_GLYPH_MAX_PX ||
            !isfinite(fbl) || !isfinite(fbt) ||
            fbl < (float)INT16_MIN || fbl > (float)INT16_MAX ||
            fbt < (float)INT16_MIN || fbt > (float)INT16_MAX) {
            *e = (GlyphEntry){ .key = key, .used = true };
            return e;
        }
        if (!t->color_atlas) {
            t->color_atlas = calloc((size_t)UI_COLOR_ATLAS_DIM * UI_COLOR_ATLAS_DIM, 4u);
            if (!t->color_atlas) {
                *e = (GlyphEntry){ .key = key, .used = true };
                return e;
            }
            t->color_dirty_y0 = UI_COLOR_ATLAS_DIM;
            t->color_dirty_y1 = 0;
        }
        uint32_t cax = t->color_shelf_x, cay = t->color_shelf_y, csh = t->color_shelf_h;
        if (cax + dw + 1u >= UI_COLOR_ATLAS_DIM) {
            cax = 1u;
            cay += csh + 1u;
            csh = 0u;
        }
        if (cay + dh + 1u >= UI_COLOR_ATLAS_DIM) {
            t->atlas_full = true;
            return NULL;
        }
        blit_bgra_scaled(t->color_atlas, cax, cay, dw, dh, bm, stride);
        t->color_shelf_x = cax + dw + 1u;
        t->color_shelf_y = cay;
        t->color_shelf_h = dh > csh ? dh : csh;
        if (cay < t->color_dirty_y0) t->color_dirty_y0 = cay;
        if (cay + dh > t->color_dirty_y1) t->color_dirty_y1 = cay + dh;
        *e = (GlyphEntry){
            .key = key,
            .x = (uint16_t)cax, .y = (uint16_t)cay, .w = (uint16_t)dw, .h = (uint16_t)dh,
            .bx = (int16_t)fbl, .by = (int16_t)fbt,
            .color = true, .used = true,
        };
        return e;
    }
    if (gw == 0 || gh == 0 || gw > GLYPH_MAX_PX || gh > GLYPH_MAX_PX ||
        bl < INT16_MIN || bl > INT16_MAX || bt < INT16_MIN || bt > INT16_MAX ||
        !bm->buffer || stride < gw || bm->pixel_mode != FT_PIXEL_MODE_GRAY) {
        // Nothing to draw (a space, unsupported pixel mode, or larger than the atlas): remember that, so it is not loaded again.
        *e = (GlyphEntry){ .key = key, .used = true };
        return e;
    }
    uint32_t ax = t->shelf_x, ay = t->shelf_y, sh = t->shelf_h;
    if (ax + gw + 1u >= UI_ATLAS_DIM) {
        ax = 1u;
        ay += sh + 1u;
        sh = 0u;
    }
    if (ay + gh + 1u >= UI_ATLAS_DIM) {
        // Never wipe here: glyphs this frame already placed name these texels.
        t->atlas_full = true;
        return NULL;
    }
    for (uint32_t r = 0; r < gh; r++) {
        // A negative pitch is FreeType's bottom-up flow: the buffer holds the last row first, so
        // top row r sits (gh - 1 - r) rows of |pitch| bytes past the buffer, never before it.
        size_t row = (size_t)(bm->pitch >= 0 ? r : gh - 1u - r) * stride;
        memcpy(t->atlas + (size_t)(ay + r) * UI_ATLAS_DIM + ax, bm->buffer + row, gw);
    }
    t->shelf_x = ax + gw + 1u;
    t->shelf_y = ay;
    t->shelf_h = gh > sh ? gh : sh;
    if (ay < t->dirty_y0) t->dirty_y0 = ay;
    if (ay + gh > t->dirty_y1) t->dirty_y1 = ay + gh;
    *e = (GlyphEntry){
        .key = key,
        .x = (uint16_t)ax, .y = (uint16_t)ay, .w = (uint16_t)gw, .h = (uint16_t)gh,
        .bx = (int16_t)bl, .by = (int16_t)bt,
        .used = true,
    };
    return e;
}

static uint64_t hash_shape_key(uint32_t font_key, const uint8_t *s, uint32_t len) {
    uint64_t h = 0xcbf29ce484222325uLL;
    for (uint32_t b = 0; b < 4u; b++) {
        h = (h ^ (((uint64_t)font_key >> (b * 8u)) & 0xFFuLL)) * 0x00000100000001b3uLL;
    }
    for (uint32_t b = 0; b < 4u; b++) {
        h = (h ^ (((uint64_t)len >> (b * 8u)) & 0xFFuLL)) * 0x00000100000001b3uLL;
    }
    for (uint32_t i = 0; i < len; i++) {
        h = (h ^ (uint64_t)s[i]) * 0x00000100000001b3uLL;
    }
    h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9uLL;
    h = (h ^ (h >> 27)) * 0x94d049bb133111ebuLL;
    return h ^ (h >> 31);
}

// The faces of the chain, in the order they were first needed, and which of them has each letter
// asked about lately. One lock for all of it: the text is measured from any thread.
typedef struct {
    UiChainFile file;
    FcCharSet  *has;
    bool        emoji;
} ChainFace;

typedef struct {
    uint32_t key;
    uint32_t face;
} ChainSeen;

#define CHAIN_SEEN_BITS 10u

static pthread_mutex_t g_chain_mu = PTHREAD_MUTEX_INITIALIZER;
static ChainFace       g_chain[UI_CHAIN_CAP];
static uint32_t        g_chain_n;
static ChainSeen       g_chain_seen[1u << CHAIN_SEEN_BITS];

// Asks Fontconfig for a face with the letter `c`. 0 if there is none, or its place plus 1.
static uint32_t chain_ask_locked(uint32_t c, bool emoji) {
    FcPattern *pat = FcPatternCreate();
    FcCharSet *want = FcCharSetCreate();
    FcPattern *m = NULL;
    uint32_t found = 0u;
    if (pat && want && FcCharSetAddChar(want, c)) {
        FcPatternAddCharSet(pat, FC_CHARSET, want);
        FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)(emoji ? "emoji" : "sans-serif"));
        if (emoji) FcPatternAddBool(pat, FC_COLOR, FcTrue);
        FcPatternAddInteger(pat, FC_WEIGHT, FC_WEIGHT_REGULAR);
        FcConfigSubstitute(NULL, pat, FcMatchPattern);
        FcDefaultSubstitute(pat);
        FcResult res = FcResultNoMatch;
        m = FcFontMatch(NULL, pat, &res);
    }
    FcCharSet *has = NULL;
    FcChar8 *file = NULL;
    // Fontconfig always answers something, whether it has the letter or not.
    if (m && FcPatternGetCharSet(m, FC_CHARSET, 0, &has) == FcResultMatch && FcCharSetHasChar(has, c) &&
        FcPatternGetString(m, FC_FILE, 0, &file) == FcResultMatch && file && strlen((const char *)file) < UI_CHAIN_PATH) {
        int index = 0;
        FcBool color = FcFalse;
        if (FcPatternGetInteger(m, FC_INDEX, 0, &index) != FcResultMatch) index = 0;
        if (FcPatternGetBool(m, FC_COLOR, 0, &color) != FcResultMatch) color = FcFalse;
        for (uint32_t i = 0u; i < g_chain_n && !found; i++) {
            if (g_chain[i].file.index == index && strcmp(g_chain[i].file.path, (const char *)file) == 0) found = i + 1u;
        }
        if (!found && g_chain_n < UI_CHAIN_CAP) {
            ChainFace *f = &g_chain[g_chain_n];
            snprintf(f->file.path, sizeof(f->file.path), "%s", (const char *)file);
            f->file.index = index;
            f->has = FcCharSetCopy(has);
            f->emoji = color == FcTrue;
            if (f->has) found = ++g_chain_n;
        }
    }
    if (m) FcPatternDestroy(m);
    if (want) FcCharSetDestroy(want);
    if (pat) FcPatternDestroy(pat);
    return found;
}

// The face for the letter `c`: its place in the chain plus 1, or 0 if none has it.
static uint32_t chain_find(uint32_t c, bool emoji) {
    uint32_t key = (c << 1u) | (emoji ? 1u : 0u);
    ChainSeen *seen = &g_chain_seen[(key * 0x9E3779B1u) >> (32u - CHAIN_SEEN_BITS)];
    pthread_mutex_lock(&g_chain_mu);
    if (seen->key != key) {
        uint32_t found = 0u;
        for (uint32_t i = 0u; i < g_chain_n && !found; i++) {
            if (g_chain[i].emoji == emoji && FcCharSetHasChar(g_chain[i].has, c)) found = i + 1u;
        }
        if (!found) found = chain_ask_locked(c, emoji);
        *seen = (ChainSeen){ .key = key, .face = found };
    }
    uint32_t face = seen->face;
    pthread_mutex_unlock(&g_chain_mu);
    return face;
}

const UiChainFile *ui_chain_file(uint32_t at) {
    pthread_mutex_lock(&g_chain_mu);
    const UiChainFile *file = at < g_chain_n ? &g_chain[at].file : NULL;
    pthread_mutex_unlock(&g_chain_mu);
    return file;
}

bool ui_chain_size(FT_Face face, uint32_t px_q4, float *shrink) {
    return ui_ft_set_size(face, px_q4, shrink);
}

bool ui_shaper_init(UiShaper *sh) {
    *sh = (UiShaper){ .whole = hb_buffer_create(), .part = hb_buffer_create() };
    return hb_buffer_allocation_successful(sh->whole) && hb_buffer_allocation_successful(sh->part);
}

void ui_shaper_release(UiShaper *sh) {
    if (sh->whole) hb_buffer_destroy(sh->whole);
    if (sh->part) hb_buffer_destroy(sh->part);
    free(sh->glyphs);
    *sh = (UiShaper){ 0 };
}

// Adds a glyph after the `n` there are and answers how many there are then. Without memory for it, it is left out.
static uint32_t put_shaped(UiShaper *sh, uint32_t n, UiShaped g) {
    if (n == sh->cap) {
        uint32_t cap = sh->cap ? sh->cap * 2u : SHAPE_INIT_CAP;
        UiShaped *grown = cap > sh->cap ? realloc(sh->glyphs, (size_t)cap * sizeof(UiShaped)) : NULL;
        if (!grown) return n;
        sh->glyphs = grown;
        sh->cap = cap;
    }
    sh->glyphs[n] = g;
    return n + 1u;
}

// Whether `c` belongs with the letter before it: an accent, a joiner, or the tone of a hand.
static bool goes_along(uint32_t c) {
    if (c == 0x200Du || (c >= 0xFE00u && c <= 0xFE0Fu) || (c >= 0x1F3FBu && c <= 0x1F3FFu) || (c >= 0xE0020u && c <= 0xE007Fu)) return true;
    hb_unicode_general_category_t kind = hb_unicode_general_category(hb_unicode_funcs_get_default(), c);
    return kind == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK || kind == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK ||
           kind == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK || kind == HB_UNICODE_GENERAL_CATEGORY_FORMAT;
}

static uint32_t scalar_bytes(uint8_t lead) { return lead < 0xC0u ? 1u : (lead < 0xE0u ? 2u : (lead < 0xF0u ? 3u : 4u)); }

// The face for the letter at `at`, which is an emoji by itself or because of the mark after it.
static uint32_t chain_face_at(const uint8_t *s, uint32_t len, uint32_t at) {
    uint32_t c = ui_utf8_scalar_at(s, len, at);
    bool emoji = ui_emoji_span_end(s, len, at, true) > at;
    return chain_find(c, emoji);
}

typedef struct {
    uint32_t from, to, face;
} ChainPiece;

#define CHAIN_PIECES 32u

// Shapes the bytes [from, to), which `own` lacks something of. `back` if they are written from right to left.
static uint32_t shape_lacking(UiShaper *sh, uint32_t n, hb_font_t *own, UiChainOpen open, void *who, const uint8_t *s, uint32_t len, uint32_t from, uint32_t to, bool back) {
    ChainPiece pieces[CHAIN_PIECES];
    uint32_t count = 0u;
    for (uint32_t at = from; at < to; ) {
        uint32_t face = chain_face_at(s, len, at);
        uint32_t end = at + scalar_bytes(s[at]);
        while (end < to && (count == CHAIN_PIECES - 1u || goes_along(ui_utf8_scalar_at(s, len, end)) || chain_face_at(s, len, end) == face)) end += scalar_bytes(s[end]);
        if (end > to) end = to;
        pieces[count++] = (ChainPiece){ .from = at, .to = end, .face = face };
        at = end;
    }
    for (uint32_t k = 0u; k < count; k++) {
        ChainPiece p = pieces[back ? count - 1u - k : k];
        UiChainFont cf = { .hb = NULL, .shrink = 1.0f };
        if (p.face != 0u && open(who, p.face - 1u, &cf)) {
            hb_buffer_clear_contents(sh->part);
            hb_buffer_set_cluster_level(sh->part, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
            hb_buffer_add_utf8(sh->part, (const char *)s, (int)len, p.from, (int)(p.to - p.from));
            hb_buffer_set_direction(sh->part, back ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
            hb_buffer_guess_segment_properties(sh->part);
            ui_hb_shape_buffer(cf.hb, cf.ft, sh->part);
            unsigned int glyphs = 0u;
            const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(sh->part, &glyphs);
            const hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(sh->part, &glyphs);
            float by = cf.shrink / 64.0f;
            for (unsigned int i = 0u; i < glyphs; i++) {
                // A mark it does not have is left out; the letter under it is there.
                if (info[i].codepoint == 0u && goes_along(ui_utf8_scalar_at(s, len, info[i].cluster))) continue;
                n = put_shaped(sh, n, (UiShaped){
                    .gid = info[i].codepoint, .cluster = info[i].cluster,
                    .adv = (float)pos[i].x_advance * by, .dx = (float)pos[i].x_offset * by, .dy = (float)pos[i].y_offset * by,
                    .face = p.face,
                });
            }
            continue;
        }
        // No face has it: the box the run's own shows for what it lacks.
        float box = (float)hb_font_get_glyph_h_advance(own, 0u) / 64.0f;
        uint32_t first = n;
        for (uint32_t at = p.from; at < p.to; at += scalar_bytes(s[at])) {
            if (at > p.from && goes_along(ui_utf8_scalar_at(s, len, at))) continue;
            n = put_shaped(sh, n, (UiShaped){ .gid = 0u, .cluster = at, .adv = box });
        }
        for (uint32_t a = first, b = n; back && a + 1u < b; a++, b--) {
            UiShaped keep = sh->glyphs[a];
            sh->glyphs[a] = sh->glyphs[b - 1u];
            sh->glyphs[b - 1u] = keep;
        }
    }
    return n;
}

// Whether the face lacks something of the cluster at glyph `i`, which ends before `*end`.
static bool cluster_lacks(const hb_glyph_info_t *info, unsigned int count, uint32_t i, uint32_t *end,
                          const uint8_t *s, uint32_t len) {
    bool lacks = false;
    uint32_t j = i;
    for (; j < count && info[j].cluster == info[i].cluster; j++) lacks = lacks || info[j].codepoint == 0u;
    *end = j;
    uint8_t ch = info[i].cluster < len ? s[info[i].cluster] : 0u;
    return lacks && ch != '\t' && ch != '\r' && ch != '\n';
}

typedef struct {
    uint32_t b0, b1;
} EmojiSpan;

// Attempts to shape the UTF-8 slice s[b0..b1) with a color emoji face from the chain.
// Returns true and appends glyphs to `sh` on success; on failure sets *fail_end_out (> 0 if
// the color face returned a non-ignorable .notdef) and leaves `sh` unchanged.
static bool try_shape_emoji_span(UiShaper *sh, uint32_t *n, UiChainOpen open, void *who,
                                 const uint8_t *s, uint32_t b0, uint32_t b1, uint32_t *fail_end_out) {
    *fail_end_out = 0u;
    uint32_t emoji_face = chain_find(ui_utf8_scalar_at(s, b1, b0), true);
    UiChainFont cf = { .hb = NULL, .ft = NULL, .shrink = 1.0f };
    if (emoji_face == 0u || !open(who, emoji_face - 1u, &cf) || !cf.ft || !FT_HAS_COLOR(cf.ft)) {
        return false;
    }
    hb_buffer_clear_contents(sh->part);
    hb_buffer_set_cluster_level(sh->part, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
    hb_buffer_add_utf8(sh->part, (const char *)(s + b0), (int)(b1 - b0), 0, (int)(b1 - b0));
    hb_buffer_set_direction(sh->part, HB_DIRECTION_LTR);
    hb_buffer_guess_segment_properties(sh->part);
    ui_hb_shape_buffer(cf.hb, cf.ft, sh->part);
    unsigned int en = 0u;
    const hb_glyph_info_t *ei = hb_buffer_get_glyph_infos(sh->part, &en);
    const hb_glyph_position_t *ep = hb_buffer_get_glyph_positions(sh->part, &en);
    uint32_t fail_end = ui_emoji_shape_fail_end(ei, en, s + b0, b1 - b0);
    if (fail_end != 0u) {
        *fail_end_out = fail_end;
        return false;
    }
    float by = cf.shrink / 64.0f;
    for (unsigned int k = 0u; k < en; k++) {
        if (ei[k].codepoint == 0u) {
            *n = put_shaped(sh, *n, (UiShaped){ .cluster = b0 + ei[k].cluster, .blank = true });
        } else {
            *n = put_shaped(sh, *n, (UiShaped){
                .gid = ei[k].codepoint, .cluster = b0 + ei[k].cluster,
                .adv = (float)ep[k].x_advance * by,
                .dx = (float)ep[k].x_offset * by,
                .dy = (float)ep[k].y_offset * by,
                .face = emoji_face,
            });
        }
    }
    return true;
}

// Shapes the bytes [from, to), all of them written from right to left (`back`) or none.
static uint32_t shape_stretch(UiShaper *sh, uint32_t n, hb_font_t *own, FT_Face ft, UiChainOpen open, void *who, const uint8_t *s, uint32_t len, uint32_t from, uint32_t to, bool back) {
    hb_buffer_clear_contents(sh->whole);
    hb_buffer_set_cluster_level(sh->whole, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
    hb_buffer_add_utf8(sh->whole, (const char *)s, (int)len, from, (int)(to - from));
    hb_buffer_set_direction(sh->whole, back ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    hb_buffer_guess_segment_properties(sh->whole);
    ui_hb_shape_buffer(own, ft, sh->whole);
    unsigned int count = 0u;
    const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(sh->whole, &count);
    const hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(sh->whole, &count);
    // For RTL stretches, identify complete emoji spans in logical byte order up front so
    // multi-scalar sequences (e.g. VS16 / ZWJ inside Hebrew or Arabic) are matched whole when
    // visual order encounters their trailing scalar first.
    EmojiSpan rtl_stack[32];
    EmojiSpan *rtl_spans = rtl_stack;
    uint32_t rtl_n = 0u, rtl_cap = 32u;
    if (back && !FT_HAS_COLOR(ft)) {
        for (uint32_t at = from; at < to; ) {
            bool missing = FT_Get_Char_Index(ft, ui_utf8_scalar_at(s, to, at)) == 0u;
            uint32_t b1 = ui_emoji_span_end(s, to, at, missing);
            if (b1 > at) {
                if (rtl_n == rtl_cap) {
                    uint32_t next_cap = rtl_cap * 2u;
                    EmojiSpan *grown = rtl_spans == rtl_stack
                        ? malloc((size_t)next_cap * sizeof(EmojiSpan))
                        : realloc(rtl_spans, (size_t)next_cap * sizeof(EmojiSpan));
                    if (grown) {
                        if (rtl_spans == rtl_stack) memcpy(grown, rtl_stack, (size_t)rtl_n * sizeof(EmojiSpan));
                        rtl_spans = grown;
                        rtl_cap = next_cap;
                    }
                }
                if (rtl_n < rtl_cap) rtl_spans[rtl_n++] = (EmojiSpan){ .b0 = at, .b1 = b1 };
                at = b1;
            } else {
                at = ui_utf8_next_off(s, to, at);
            }
        }
    }
    uint32_t rtl_sp = rtl_n;
    uint32_t failed_emoji_start = 0u, failed_emoji_end = 0u;
    for (uint32_t i = 0u; i < count; ) {
        uint32_t end = i;
        bool lacks = cluster_lacks(info, count, i, &end, s, len);
        uint32_t b0 = info[i].cluster;
        uint8_t ch = b0 < len ? s[b0] : 0u;
        // Prefer a color emoji face for emoji spans even when the primary monochrome face covers them.
        if (!FT_HAS_COLOR(ft) && ch != '\t' && ch != '\r' && ch != '\n' && b0 >= from && b0 < to) {
            if (back) {
                while (rtl_sp > 0u && rtl_spans[rtl_sp - 1u].b0 > b0) rtl_sp--;
                if (rtl_sp > 0u && b0 >= rtl_spans[rtl_sp - 1u].b0 && b0 < rtl_spans[rtl_sp - 1u].b1) {
                    uint32_t sp_b0 = rtl_spans[rtl_sp - 1u].b0;
                    uint32_t sp_b1 = rtl_spans[rtl_sp - 1u].b1;
                    rtl_sp--;
                    uint32_t fail_end = 0u;
                    if (try_shape_emoji_span(sh, &n, open, who, s, sp_b0, sp_b1, &fail_end)) {
                        i = end;
                        while (i < count && info[i].cluster >= sp_b0 && info[i].cluster < sp_b1) i++;
                        continue;
                    }
                }
            } else if (!(b0 >= failed_emoji_start && b0 < failed_emoji_end)) {
                uint32_t b1 = ui_emoji_span_end(s, to, b0, lacks);
                uint32_t next_off = ui_utf8_next_off(s, to, b0);
                bool ltr_ok = i == 0u || info[i - 1u].cluster <= b0;
                if (b1 > b0 && (b1 == next_off || ltr_ok)) {
                    uint32_t fail_end = 0u;
                    if (try_shape_emoji_span(sh, &n, open, who, s, b0, b1, &fail_end)) {
                        i = end;
                        while (i < count && info[i].cluster >= b0 && info[i].cluster < b1) i++;
                        continue;
                    }
                    if (fail_end > 0u) {
                        failed_emoji_start = b0;
                        failed_emoji_end = b0 + fail_end;
                    }
                }
            }
        }
        if (!lacks) {
            if (ch == '\t' || ch == '\r' || ch == '\n') {
                hb_codepoint_t space = 0u;
                float adv = ch == '\t' && hb_font_get_nominal_glyph(own, ' ', &space)
                    ? (float)hb_font_get_glyph_h_advance(own, space) / 64.0f : 0.0f;
                n = put_shaped(sh, n, (UiShaped){ .cluster = b0, .adv = adv, .blank = true });
                i = end;
                continue;
            }
            for (; i < end; i++) {
                n = put_shaped(sh, n, (UiShaped){
                    .gid = info[i].codepoint, .cluster = info[i].cluster,
                    .adv = (float)pos[i].x_advance / 64.0f, .dx = (float)pos[i].x_offset / 64.0f, .dy = (float)pos[i].y_offset / 64.0f,
                });
            }
            continue;
        }
        // What is missing in a row goes together, so that its letters can join.
        uint32_t first = i;
        while (i < count && cluster_lacks(info, count, i, &end, s, len)) i = end;
        uint32_t a = back ? info[i - 1u].cluster : info[first].cluster;
        uint32_t b = back ? (first > 0u ? info[first - 1u].cluster : to) : (i < count ? info[i].cluster : to);
        n = shape_lacking(sh, n, own, open, who, s, len, a, b, back);
    }
    if (rtl_spans != rtl_stack) free(rtl_spans);
    return n;
}

#if UI_LINUX_HAS_BIDI
// Whether any letter is of those written from right to left.
static bool any_backward(const uint8_t *s, uint32_t len) {
    for (uint32_t at = 0u; at < len; at++) {
        if (s[at] < 0xD6u) continue;
        uint32_t c = ui_utf8_scalar_at(s, len, at);
        if ((c >= 0x0590u && c <= 0x08FFu) || (c >= 0xFB1Du && c <= 0xFDFFu) || (c >= 0xFE70u && c <= 0xFEFEu) ||
            (c >= 0x10800u && c <= 0x10FFFu) || (c >= 0x1E800u && c <= 0x1EFFFu)) return true;
    }
    return false;
}

// Shapes a run with letters of both kinds, by the rules of Unicode for a text that reads from left to
// right, or from right to left if it starts with the mark for that (U+200F). The other marks that would
// turn letters around are not obeyed: they are only ever in the name of a file to pass one ending off
// as another. False if there was no memory for it.
static bool shape_both_ways(UiShaper *sh, uint32_t *n, hb_font_t *own, FT_Face ft, UiChainOpen open, void *who, const uint8_t *s, uint32_t len) {
    typedef struct {
        FriBidiChar        c;
        FriBidiCharType    type;
        FriBidiBracketType bracket;
        uint32_t           at;
        FriBidiLevel       level;
    } Room;
    void *room = malloc(((size_t)len + 1u) * sizeof(Room));
    if (!room) return false;
    FriBidiChar *c = room;
    FriBidiCharType *type = (FriBidiCharType *)(c + len);
    FriBidiBracketType *bracket = (FriBidiBracketType *)(type + len);
    uint32_t *at = (uint32_t *)(bracket + len);
    FriBidiLevel *level = (FriBidiLevel *)(at + len + 1u);
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < len; count++) {
        c[count] = ui_utf8_scalar_at(s, len, i);
        at[count] = i;
        i += scalar_bytes(s[i]);
    }
    at[count] = len;
    fribidi_get_bidi_types(c, (FriBidiStrIndex)count, type);
    for (uint32_t i = 0u; i < count; i++) {
        if (FRIBIDI_IS_EXPLICIT(type[i]) || FRIBIDI_IS_ISOLATE(type[i])) type[i] = FRIBIDI_TYPE_BN;
    }
    fribidi_get_bracket_types(c, (FriBidiStrIndex)count, type, bracket);
    FriBidiParType whole = count > 0u && c[0] == 0x200Fu ? FRIBIDI_PAR_RTL : FRIBIDI_PAR_LTR;
    bool known = fribidi_get_par_embedding_levels_ex(type, bracket, (FriBidiStrIndex)count, &whole, level) != 0;
    for (uint32_t i = 0u; known && i < count; ) {
        uint32_t end = i;
        while (end < count && (level[end] > 0) == (level[i] > 0)) end++;
        // What goes from right to left is drawn from its end, and the numbers in it the usual way.
        for (uint32_t k = end; k > i; ) {
            uint32_t from = k - 1u;
            while (from > i && level[from - 1u] == level[k - 1u]) from--;
            *n = shape_stretch(sh, *n, own, ft, open, who, s, len, at[from], at[k], (level[from] & 1) != 0);
            k = from;
        }
        i = end;
    }
    free(room);
    return known;
}
#endif

uint32_t ui_shape_run(UiShaper *sh, hb_font_t *own, FT_Face ft, UiChainOpen open, void *who, const uint8_t *s, uint32_t len) {
    // HarfBuzz's UTF-8 entry points take int lengths; a run longer than int can hold is cut there.
    if (len > 0x7FFFFFFFu) len = 0x7FFFFFFFu;
#if UI_LINUX_HAS_BIDI
    uint32_t n = 0u;
    if (any_backward(s, len) && shape_both_ways(sh, &n, own, ft, open, who, s, len)) return n;
#endif
    return shape_stretch(sh, 0u, own, ft, open, who, s, len, 0u, len, false);
}

typedef struct {
    UiText  *t;
    uint16_t size_milli;
} ChainAt;

static bool open_chained(void *who, uint32_t at, UiChainFont *out) {
    const ChainAt *w = who;
    SizedFont *f = get_font(w->t, CHAIN_SLOT + at, w->size_milli);
    if (!f) return false;
    *out = (UiChainFont){ .hb = f->hb, .ft = f->ft, .shrink = f->shrink };
    return true;
}

// Shapes 'len' bytes. Answers the glyph count and, through width_px, their whole advance, and
// returns the glyphs in *out_glyphs.
static uint32_t shape(UiText *t, SizedFont *f, uint16_t size_milli, const uint8_t *s, uint32_t len, float *width_px, const Shaped **out_glyphs) {
    if (!s || len == 0u) {
        *width_px = 0.0f;
        *out_glyphs = t->shaper.glyphs;
        return 0u;
    }
    bool cacheable = len <= SHAPE_CACHE_MAX_BYTES;
    uint64_t key_hash = 0uLL;
    ShapeEntry *victim = NULL;
    if (cacheable) {
        key_hash = hash_shape_key(f->key, s, len);
        ShapeEntry *set = &t->shapes[(key_hash & (SHAPE_CACHE_SETS - 1u)) * SHAPE_CACHE_WAYS];
        for (uint32_t way = 0; way < SHAPE_CACHE_WAYS; way++) {
            if (set[way].used && set[way].hash == key_hash && set[way].font_key == f->key &&
                set[way].byte_len == len &&
                memcmp(shape_entry_bytes(&set[way]), s, (size_t)len) == 0) {
                set[way].last_use = ++t->clock;
                *width_px = set[way].width_px;
                *out_glyphs = set[way].glyph_count > 0u ? shape_entry_glyphs(&set[way]) : t->shaper.glyphs;
                return set[way].glyph_count;
            }
            if (!set[way].used) {
                if (!victim || victim->used) victim = &set[way];
            } else if (!victim || (victim->used && set[way].last_use < victim->last_use)) {
                victim = &set[way];
            }
        }
    }
    ChainAt who = { .t = t, .size_milli = size_milli };
    uint32_t n = ui_shape_run(&t->shaper, f->hb, f->ft, open_chained, &who, s, len);
    float w = 0.0f;
    for (uint32_t i = 0; i < n; i++) w += t->shaper.glyphs[i].adv;
    *width_px = w;
    if (cacheable && victim && n <= SHAPE_CACHE_MAX_GLYPHS) {
        size_t glyph_bytes = (size_t)n * sizeof(Shaped);
        size_t total = glyph_bytes + (size_t)len;
        void *raw = malloc(total);
        if (raw) {
            if (n > 0u) memcpy(raw, t->shaper.glyphs, glyph_bytes);
            memcpy((uint8_t *)raw + glyph_bytes, s, (size_t)len);
            free(victim->buf);
            *victim = (ShapeEntry){
                .hash = key_hash, .last_use = ++t->clock,
                .font_key = f->key,
                .byte_len = len, .glyph_count = n, .width_px = w,
                .buf = raw, .used = true,
            };
            *out_glyphs = n > 0u ? shape_entry_glyphs(victim) : t->shaper.glyphs;
            return n;
        }
    }
    *out_glyphs = t->shaper.glyphs;
    return n;
}

typedef struct {
    blood_f16x4 color;
    uint32_t    clip_ix;
    GlyphInst  *out;
    uint32_t    n;
    uint32_t    cap;
    // The run's TextRun.shift in pixels and its TextRun.loose: zero for a run at rest.
    float       shift_x, shift_y, loose, zoom, zoom_y;
    // Per-run baseline-snap range (snap_min_px <= 0 <= snap_max_px) and emitted quad Y bounds (px).
    float       snap_min_px, snap_max_px, glyph_y0_px, glyph_y1_px;
} Emit;

static void emit_glyph(UiText *t, Emit *em, SizedFont *f, uint32_t gid, float gx, float base_px, float dy) {
    if (em->n >= em->cap || !isfinite(gx) || !isfinite(base_px) || !isfinite(dy)) return;
    bool single_bin = f->is_color || f->shrink != 1.0f || (f->key & 0xFFFFu) > GLYPH_SINGLE_BIN_PX * 4u;
    float fl = single_bin ? roundf(gx) : floorf(gx);
    uint32_t subbin = single_bin ? 0u : ((uint32_t)floorf((gx - fl) * 4.0f) & 3u);
    const GlyphEntry *e = raster(t, f, gid, subbin);
    if (!e || e->w == 0 || e->h == 0) return;
    float inv = 1.0f / (float)(e->color ? UI_COLOR_ATLAS_DIM : UI_ATLAS_DIM);
    GlyphInst *g = &em->out[em->n++];
    // At rest a glyph is the raster of its quarter-pixel bin on a whole pixel, and its baseline is
    // on a whole pixel. A run in motion is that same raster moved by its shift, between pixels
    // (glyph_fs), plus the share of the rest's rounding it has let go of.
    float raw_y = base_px - dy;
    float snap_y = roundf(raw_y);
    g->pos = (blood_f32x2){ fl + (float)e->bx, snap_y - (float)e->by };
    if (em->shift_x != 0.0f || em->shift_y != 0.0f || em->loose != 0.0f) {
        g->pos = (blood_f32x2){
            g->pos[0] + em->shift_x + em->loose * (gx - fl - 0.25f * (float)subbin),
            g->pos[1] + em->shift_y + em->loose * (raw_y - snap_y),
        };
    }
    if (em->zoom != 1.0f || em->zoom_y != 1.0f) {
        g->pos = (blood_f32x2){ g->pos[0] * em->zoom, g->pos[1] * em->zoom_y };
    }
    // Negative color.a marks a BGRA8 color-atlas glyph carrying opacity -color.a (matching
    // color_glyph_fs in shaders.wgsl.inc); tr->rgba[3] == 0 runs are already skipped.
    g->color = e->color
        ? (blood_f16x4){ (_Float16)0.0f, (_Float16)0.0f, (_Float16)0.0f, (_Float16)(-(float)em->color[3]) }
        : em->color;
    g->size = (blood_f16x2){ (_Float16)(e->w * em->zoom), (_Float16)(e->h * em->zoom_y) };
    if (em->loose < 1.0f && isfinite(raw_y) && isfinite(g->pos[1])) {
        float snap_off = (1.0f - em->loose) * (snap_y - raw_y) * em->zoom_y;
        if (snap_off < em->snap_min_px) em->snap_min_px = snap_off;
        if (snap_off > em->snap_max_px) em->snap_max_px = snap_off;
        float gy0 = floorf(g->pos[1]);
        float gy1 = gy0 + (float)g->size[1] + ceilf(g->pos[1] - gy0);
        if (isfinite(gy0) && gy0 < em->glyph_y0_px) em->glyph_y0_px = gy0;
        if (isfinite(gy1) && gy1 > em->glyph_y1_px) em->glyph_y1_px = gy1;
    }
    g->uv_pos = (blood_f16x2){ (_Float16)((float)e->x * inv), (_Float16)((float)e->y * inv) };
    g->uv_size = (blood_f16x2){ (_Float16)((float)e->w * inv), (_Float16)((float)e->h * inv) };
    g->clip_ix = em->clip_ix;
}

// Whether some letter goes from right to left.
static bool goes_back(const Shaped *g, uint32_t n) {
    for (uint32_t i = 1u; i < n; i++) {
        if (g[i].cluster < g[i - 1u].cluster) return true;
    }
    return false;
}

// How many of the first bytes of a run fit in `room`, and how wide they are.
static uint32_t bytes_that_fit(const Shaped *g, uint32_t n, uint32_t len, float room, float *width) {
    uint32_t fits = 0u, over = len + 1u;
    *width = 0.0f;
    while (over - fits > 1u) {
        uint32_t mid = fits + (over - fits) / 2u;
        float w = 0.0f;
        for (uint32_t i = 0u; i < n; i++) w += g[i].cluster < mid ? g[i].adv : 0.0f;
        if (w <= room) {
            fits = mid;
            *width = w;
        } else {
            over = mid;
        }
    }
    return fits;
}

// Those of the shaped glyphs [i0, i1) that come from the first `bytes` of the text, from pen x_px on
// the baseline base_px.
static void emit_range(UiText *t, Emit *em, SizedFont *f, uint16_t size_milli, const Shaped *shaped, uint32_t i0, uint32_t i1, uint32_t bytes, float x_px, float base_px) {
    float pen = x_px;
    uint32_t face = 0u;
    SizedFont *from = f;
    for (uint32_t i = i0; i < i1; i++) {
        const Shaped *g = &shaped[i];
        if (g->cluster >= bytes) continue;
        if (g->face != face) {
            face = g->face;
            from = face == 0u ? f : get_font(t, CHAIN_SLOT + face - 1u, size_milli);
        }
        if (from && !g->blank) emit_glyph(t, em, from, g->gid, pen + g->dx, base_px, g->dy);

        pen += g->adv;
    }
}

static void emit_line(UiText *t, Emit *em, SizedFont *f, const uint8_t *s, uint32_t len, const TextRun *tr) {
    float sc = t->scale;
    float box_x = tr->rect[0] * sc, box_w = tr->rect[2] * sc;
    float tw = 0.0f;
    const Shaped *shaped = NULL;
    uint32_t n = shape(t, f, tr->size_milli, s, len, &tw, &shaped);
    uint32_t keep = n, bytes = UINT32_MAX;
    uint32_t ell = 0;
    float kept_px = 0.0f;
    if (tw > (tr->rect[2] + 1.0f) * sc && tr->rect[2] > 20.0f) {
        // Too wide: as many glyphs as fit beside an ellipsis, then the ellipsis.
        float ell_adv = 0.0f;
        ell = FT_Get_Char_Index(f->ft, 0x2026u);
        if (ell && FT_Load_Glyph(f->ft, ell, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) == 0) ell_adv = (float)f->ft->glyph->advance.x / 64.0f;
        keep = 0;
        while (keep < n && kept_px + shaped[keep].adv <= box_w - ell_adv) kept_px += shaped[keep++].adv;
        if (keep == n) {
            ell = 0;
        } else if (goes_back(shaped, n)) {
            // The glyphs at the right are not the end of the text.
            bytes = bytes_that_fit(shaped, n, len, box_w - ell_adv, &kept_px);
            keep = n;
        }
        tw = kept_px + ell_adv;
    }
    float ox = box_x + ui_align_offset(tr->align, box_w, tw);
    float base = ui_single_line_baseline(
        tr, sc, f->ascent_px, f->descent_px, f->line_px, f->cap_px);
    emit_range(t, em, f, tr->size_milli, shaped, 0, keep, bytes, ox, base);
    if (ell) emit_glyph(t, em, f, ell, ox + kept_px, base, 0.0f);
}

// A run taller than 2.2 lines: each paragraph wrapped greedily at its spaces.
// Returns the number of lines visited; when em is NULL, counts lines without rasterizing.
static uint32_t emit_wrapped(UiText *t, Emit *em, SizedFont *f, const uint8_t *s, uint32_t len, const TextRun *tr) {
    float sc = t->scale;
    float box_x = tr->rect[0] * sc, box_w = tr->rect[2] * sc;
    float top = tr->rect[1] * sc;
    float bottom = (tr->rect[1] + tr->rect[3]) * sc;
    double rel_bottom = (double)tr->rect[3] * (double)sc + 0.5;
    bool untrimmed = false;
    float pitch_pt = ui_run_line_pitch(tr, &untrimmed);
    bool explicit_pitch = pitch_pt > 0.0f;
    float pitch = explicit_pitch ? pitch_pt * sc : f->line_px;
    float nat_px = 0.0f, nat_base = 0.0f;
    ui_norm_line_metrics(f->ascent_px, f->descent_px, f->line_px, &nat_px, &nat_base);
    float inset = untrimmed ? ui_line_inset(pitch, nat_px, nat_base) : 0.0f;
    float base0 = explicit_pitch
        ? (top + inset + nat_base)
        : (tr->rect[1] * sc + pitch - f->descent_px);
    float base = base0;
    uint32_t line_idx = 0u;
    uint32_t p0 = 0;
    while (p0 <= len) {
        if (line_idx == UINT32_MAX || (em && em->n >= em->cap)) return line_idx;
        uint32_t p1 = p0;
        while (p1 < len && s[p1] != '\n' && s[p1] != '\r') p1++;
        float pw = 0.0f;
        const Shaped *shaped = NULL;
        uint32_t n = p1 > p0 ? shape(t, f, tr->size_milli, s + p0, p1 - p0, &pw, &shaped) : 0u;
        uint32_t start = 0;
        do {
            if (line_idx == UINT32_MAX || (em && em->n >= em->cap)) return line_idx;
            if (explicit_pitch) {
                double rel_end = untrimmed
                    ? ((double)line_idx + 1.0) * (double)pitch
                    : (double)line_idx * (double)pitch + (double)nat_px;
                if (!(rel_end <= rel_bottom)) return line_idx;
                base = base0 + (float)line_idx * pitch;
            } else if (base + f->descent_px > bottom + 0.5f) {
                return line_idx;
            }
            float w = 0.0f;
            uint32_t i = start, brk = UINT32_MAX;
            while (i < n) {
                float a = shaped[i].adv;
                bool space = shaped[i].cluster < p1 - p0 && s[p0 + shaped[i].cluster] == ' ';
                if (w + a > box_w && i > start) {
                    // HostText.wrap consumes the first space if none in this run fit.
                    if (space && brk != i - 1u) brk = i;
                    break;
                }
                if (space) brk = i;
                w += a;
                i++;
            }
            uint32_t end = i, next = i;
            if (i < n && brk != UINT32_MAX && brk > start) { end = brk; next = brk + 1; }
            if (em) {
                float ox = box_x;
                uint8_t al = tr->align & 0x03u;
                if (al == 1u || al == 2u) {
                    uint32_t trim_start = start, trim_end = end;
                    float lead_w = 0.0f;
                    // HarfBuzz emits monotone descending clusters for RTL paragraphs, placing
                    // logically trailing spaces at the visual start of the line.
                    if (end - start > 1u && shaped[start].cluster > shaped[end - 1u].cluster) {
                        while (trim_start < end && s[p0 + shaped[trim_start].cluster] == ' ') {
                            lead_w += shaped[trim_start].adv;
                            trim_start++;
                        }
                    } else {
                        while (trim_end > start && s[p0 + shaped[trim_end - 1u].cluster] == ' ') {
                            trim_end--;
                        }
                    }
                    float lw = 0.0f;
                    for (uint32_t k = trim_start; k < trim_end; k++) lw += shaped[k].adv;
                    ox += ui_align_offset(al, box_w, lw);
                    if (trim_start < end && isfinite(lead_w)) ox -= lead_w;
                }
                emit_range(t, em, f, tr->size_milli, shaped, start, end, UINT32_MAX, ox, base);
            }
            if (!explicit_pitch) base += pitch;
            line_idx++;
            start = next;
        } while (start < n);
        if (p1 >= len) break;
        p0 = p1 + ((s[p1] == '\r' && p1 + 1u < len && s[p1 + 1u] == '\n') ? 2u : 1u);
    }
    return line_idx;
}

uint32_t ui_text_shape(
    UiText *t,
    const TextRun *runs, uint32_t run_count,
    const uint8_t *text_bytes, uint64_t text_len,
    bool overlay,
    GlyphInst *out, uint32_t start, uint32_t cap,
    ClipRect *clips, uint32_t *clip_count, uint32_t clip_cap, uint32_t frame_clips
) {
    return ui_text_shape_band(t, runs, run_count, text_bytes, text_len, overlay,
        out, start, cap, clips, clip_count, clip_cap, frame_clips, -1);
}

uint32_t ui_text_shape_band(
    UiText *t,
    const TextRun *runs, uint32_t run_count,
    const uint8_t *text_bytes, uint64_t text_len,
    bool overlay,
    GlyphInst *out, uint32_t start, uint32_t cap,
    ClipRect *clips, uint32_t *clip_count, uint32_t clip_cap, uint32_t frame_clips,
    int32_t want_band
) {
    if (!t || !runs || !text_bytes || !out || want_band > (int32_t)UI_MAX_DRAW_BAND) return 0;
    Emit em = { .out = out, .n = start, .cap = cap };
    for (uint32_t i = 0; i < run_count; i++) {
        const TextRun *tr = &runs[i];
        if (((tr->align & UI_RUN_OVERLAY) != 0) != overlay) continue;
        if (want_band >= 0 && ui_run_band(tr) != (uint32_t)want_band) continue;
        // size_milli == 0 encodes a non-positive/NaN/Inf point size: draw zero pixels.
        if (tr->size_milli == 0u) continue;
        if (tr->byte_len == 0 || (uint64_t)tr->byte_off + (uint64_t)tr->byte_len > text_len) continue;
        if (!isfinite(tr->rect[0]) || !isfinite(tr->rect[1]) || !isfinite(tr->rect[2]) || !isfinite(tr->rect[3])) continue;
        if (!(tr->rect[2] > 1.0f) || !(tr->rect[3] > 1.0f) || tr->rgba[3] == 0) continue;

        // A run in motion is drawn TextRun.shift points from its rect.
        float shift_x = isfinite(tr->shift[0]) ? tr->shift[0] : 0.0f;
        float shift_y = isfinite(tr->shift[1]) ? tr->shift[1] : 0.0f;
        em.shift_x = shift_x * t->scale;
        em.shift_y = shift_y * t->scale;
        em.loose = isfinite(tr->loose) ? fminf(fmaxf(tr->loose, 0.0f), 1.0f) : 0.0f;

        bool clip_indexed = (tr->align & UI_RUN_CLIP_INDEX) != 0u;
        bool banded = (tr->align & (UI_RUN_BANDED | UI_RUN_CLIP_INDEX)) == (UI_RUN_BANDED | UI_RUN_CLIP_INDEX);
        ClipRect ref_clip = { { 0.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f, 0.0f } };
        bool has_ref = false;
        bool has_clip = false;
        float parent_y = 0.0f, parent_h = 0.0f;
        bool trim_cap = (tr->align & UI_RUN_TRIM_CAP) != 0u;
        bool untrimmed = false;
        float pitch_pt = ui_run_line_pitch(tr, &untrimmed);
        // Untrimmed pitched runs can shift outside tr->rect (including zero-cap_px fonts with
        // UI_RUN_TRIM_CAP), so defer vertical culling until font metrics are loaded.
        bool defer_vclip = untrimmed && pitch_pt > 0.0f;
        // Glyphs are clipped to the run's rect, where it is drawn, cut by its clip when it has one.
        float box_y = tr->rect[1] + shift_y, box_h = tr->rect[3];
        float cx = tr->rect[0] + shift_x, cy = box_y, cw = tr->rect[2], ch = box_h;
        if (clip_indexed) {
            uint32_t ref_ix = 0u;
            memcpy(&ref_ix, &tr->clip, sizeof(ref_ix));
            if (!(banded && ref_ix == UI_NO_CLIP)) {
                if (!clips || ref_ix >= frame_clips || ref_ix >= clip_cap) continue;
                ref_clip = clips[ref_ix];
                if (!isfinite(ref_clip.rect[0]) || !isfinite(ref_clip.rect[1]) ||
                    !isfinite(ref_clip.rect[2]) || !isfinite(ref_clip.rect[3])) continue;
                if (ref_clip.rect[0] != 0.0f || ref_clip.rect[1] != 0.0f || ref_clip.rect[2] != 0.0f || ref_clip.rect[3] != 0.0f) {
                    float x0 = fmaxf(cx, ref_clip.rect[0]), y0 = fmaxf(cy, ref_clip.rect[1]);
                    float x1 = fminf(cx + cw, ref_clip.rect[0] + ref_clip.rect[2]), y1 = fminf(cy + ch, ref_clip.rect[1] + ref_clip.rect[3]);
                    cx = x0; cy = y0; cw = fmaxf(0.0f, x1 - x0); ch = fmaxf(0.0f, y1 - y0);
                    has_ref = true;
                    has_clip = true;
                    parent_y = ref_clip.rect[1];
                    parent_h = ref_clip.rect[3];
                }
            }
        } else if (tr->clip[0] != 0.0f || tr->clip[1] != 0.0f || tr->clip[2] != 0.0f || tr->clip[3] != 0.0f) {
            if (!isfinite(tr->clip[0]) || !isfinite(tr->clip[1]) ||
                !isfinite(tr->clip[2]) || !isfinite(tr->clip[3])) continue;
            float x0 = fmaxf(cx, tr->clip[0]), y0 = fmaxf(cy, tr->clip[1]);
            float x1 = fminf(cx + cw, tr->clip[0] + tr->clip[2]), y1 = fminf(cy + ch, tr->clip[1] + tr->clip[3]);
            cx = x0; cy = y0; cw = fmaxf(0.0f, x1 - x0); ch = fmaxf(0.0f, y1 - y0);
            has_clip = true;
            parent_y = tr->clip[1];
            parent_h = tr->clip[3];
        }
        if (!isfinite(cx) || !isfinite(cy) || !isfinite(box_y) || !(cw > 0.5f) ||
            (!defer_vclip && !(ch > 0.5f)) || (has_clip && !(parent_h > 0.5f))) continue;
        // Every text run requires a clip slot; fail closed (drop) when the clip table is full.
        if (!clips || !clip_count || *clip_count >= clip_cap) continue;
        if (defer_vclip && em.n >= em.cap) continue;
        SizedFont *f = get_font(t, tr->face, tr->size_milli);
        if (!f) continue;
        const uint8_t *s = text_bytes + tr->byte_off;
        em.zoom = ui_run_scale(tr);
        em.zoom_y = ui_run_scale_y(tr, em.zoom);
        TextRun natural;
        if (em.zoom != 1.0f || em.zoom_y != 1.0f) {
            natural = ui_natural_run_xy(tr, em.zoom, em.zoom_y);
            tr = &natural;
            em.loose = 1.0f;
            em.shift_x /= em.zoom;
            em.shift_y /= em.zoom_y;
        }
        float size_pt = (float)tr->size_milli / 64.0f;
        bool wrapped = !trim_cap && tr->rect[3] > size_pt * 2.2f;
        bool has_fade_y = ui_run_has_fade_y(tr, clip_indexed, has_ref, ref_clip);
        UiVclipPlan vp = {
            .defer = defer_vclip, .has_ref = has_ref, .has_clip = has_clip,
            .has_fade_y = has_fade_y, .sc = t->scale, .box_y = box_y, .box_h = box_h,
            .cx = cx, .cy = cy, .cw = cw, .ch = ch, .zoom_y = em.zoom_y, .shift_y = shift_y,
            .parent_y = parent_y, .parent_h = parent_h, .ref_clip = ref_clip,
        };
        if (defer_vclip) {
            UiVclipStatus st = ui_vclip_plan(&vp, tr, wrapped, trim_cap, pitch_pt,
                f->ascent_px, f->descent_px, f->line_px, f->cap_px);
            if (st == UI_VCLIP_DROP) continue;
            if (st == UI_VCLIP_COUNT && !ui_vclip_apply_count(
                    &vp, emit_wrapped(t, NULL, f, s, tr->byte_len, tr))) continue;
        }
        ClipRect want_clip;
        if (!ui_vclip_make_clip(&vp, &want_clip)) continue;
        uint32_t slot = *clip_count;
        uint32_t clip_ix = slot;
        if (has_fade_y) {
            uint32_t feather = (uint32_t)lrintf(fminf(255.0f, tr->fade_y) * 64.0f) & 0x3FFFu;
            clip_ix |= feather << 16;
        }
        uint32_t pol = (tr->align & UI_RUN_ON_LIGHT) ? 1u : ((tr->align & UI_RUN_ON_DARK) ? 2u : 0u);
        em.clip_ix = clip_ix | (pol << 30);
        float a = (float)tr->rgba[3] / 255.0f;
        em.color = (blood_f16x4){
            (_Float16)(srgb_to_lin(tr->rgba[0]) * a), (_Float16)(srgb_to_lin(tr->rgba[1]) * a),
            (_Float16)(srgb_to_lin(tr->rgba[2]) * a), (_Float16)a,
        };
        em.snap_min_px = 0.0f;
        em.snap_max_px = 0.0f;
        em.glyph_y0_px = INFINITY;
        em.glyph_y1_px = -INFINITY;
        uint32_t g_start = em.n;
        uint32_t drawn = 0u;
        if (wrapped) drawn = emit_wrapped(t, &em, f, s, tr->byte_len, tr);
        else emit_line(t, &em, f, s, tr->byte_len, tr);
        if (!ui_vclip_finish(&vp, em.n != g_start, drawn, &want_clip)) {
            em.n = g_start;
            continue;
        }
        if (em.n > g_start) {
            ui_vclip_cover_snap(&vp, em.snap_min_px, em.snap_max_px,
                                em.glyph_y0_px, em.glyph_y1_px, &want_clip);
        }
        clips[slot] = want_clip;
        (*clip_count)++;
    }
    return em.n - start;
}

bool ui_text_take_dirty(UiText *t, uint32_t *y0, uint32_t *y1) {
    if (!t || t->dirty_y1 <= t->dirty_y0) return false;
    *y0 = t->dirty_y0;
    *y1 = t->dirty_y1 > UI_ATLAS_DIM ? UI_ATLAS_DIM : t->dirty_y1;
    t->dirty_y0 = UI_ATLAS_DIM;
    t->dirty_y1 = 0;
    return true;
}

uint32_t ui_text_shape_px(
    UiText *t, const TextRun *runs, uint32_t run_count,
    const uint8_t *text_bytes, uint32_t text_len, float px_scale,
    GlyphInst *out, uint32_t out_base, uint32_t out_cap,
    ClipRect *clips, uint32_t *clip_count, uint32_t clip_cap,
    uint32_t frame_clips
) {
    if (!t || !isfinite(px_scale) || px_scale < 0.25f) return 0u;
    float saved = t->scale;
    t->scale = px_scale;
    uint32_t n = ui_text_shape(t, runs, run_count, text_bytes, text_len, false,
                               out, out_base, out_cap, clips, clip_count, clip_cap, frame_clips);
    t->scale = saved;
    return n;
}

const uint8_t *ui_text_atlas(const UiText *t) {
    return t ? t->atlas : NULL;
}

bool ui_text_take_color_dirty(UiText *t, uint32_t *y0, uint32_t *y1) {
    if (!t || !t->color_atlas || t->color_dirty_y1 <= t->color_dirty_y0) return false;
    *y0 = t->color_dirty_y0;
    *y1 = t->color_dirty_y1 > UI_COLOR_ATLAS_DIM ? UI_COLOR_ATLAS_DIM : t->color_dirty_y1;
    t->color_dirty_y0 = UI_COLOR_ATLAS_DIM;
    t->color_dirty_y1 = 0;
    return true;
}

const uint8_t *ui_text_color_atlas(const UiText *t) {
    return t ? t->color_atlas : NULL;
}

// Matches ui.engine.size_pt_to_milli in pkg/ui/gpu/abi.blood for finite sizes; invalid/non-finite sizes return 0.
static uint16_t ft_size_milli(float size_pt) {
    if (!(size_pt > 0.0f) || !isfinite(size_pt)) return 0u;
    if (size_pt >= 1023.984375f) return 65535u;
    long long sm = llround((double)size_pt * 64.0);
    if (sm < 1) sm = 1;
    return (uint16_t)sm;
}

bool ui_text_font_metrics(UiText *t, float size_pt, uint32_t face, float out[4]) {
    if (!t || !out) return false;
    uint16_t sm = ft_size_milli(size_pt);
    if (sm == 0u) return false;
    // Clamp out-of-range face slots to 0 so face == UI_FACE_SLOTS never selects one of the chain.
    uint32_t slot = face < UI_FACE_SLOTS ? face : 0u;
    SizedFont *f = get_font(t, slot, sm);
    if (!f) return false;
    float sc = (isfinite(t->scale) && t->scale > 0.0f) ? t->scale : 1.0f;
    float asc = f->ascent_px / sc;
    float desc = fmaxf(f->descent_px / sc, 0.0f);
    float line = fmaxf(f->line_px / sc, asc + desc);
    float lead = fmaxf(line - asc - desc, 0.0f);
    float cap = fmaxf(f->cap_px / sc, 0.0f);
    if (!isfinite(asc) || !(asc > 0.0f) || !isfinite(desc) || !isfinite(lead) || !isfinite(cap)) {
        return false;
    }
    out[0] = asc;
    out[1] = desc;
    out[2] = lead;
    out[3] = cap;
    return true;
}

#else
#include <errno.h>

UiText *ui_text_create(float scale) {
    (void)scale;
    errno = ENOSYS;
    return NULL;
}

void ui_text_destroy(UiText *t) {
    (void)t;
}

void ui_text_set_scale(UiText *t, float scale) {
    (void)t; (void)scale;
}
uint32_t ui_text_shape_px(
    UiText *t, const TextRun *runs, uint32_t run_count,
    const uint8_t *text_bytes, uint32_t text_len, float px_scale,
    GlyphInst *out, uint32_t out_base, uint32_t out_cap,
    ClipRect *clips, uint32_t *clip_count, uint32_t clip_cap,
    uint32_t frame_clips
) {
    (void)t; (void)runs; (void)run_count; (void)text_bytes; (void)text_len; (void)px_scale;
    (void)out; (void)out_base; (void)out_cap; (void)clips; (void)clip_count; (void)clip_cap;
    (void)frame_clips;
    return 0u;
}

bool ui_text_begin_frame(UiText *t) {
    (void)t;
    return false;
}

bool ui_text_register_face(UiText *t, uint32_t face, const uint8_t *spec, uint64_t spec_len, uint32_t weight) {
    (void)t; (void)face; (void)spec; (void)spec_len; (void)weight;
    errno = ENOSYS;
    return false;
}

uint32_t ui_text_shape(
    UiText *t,
    const TextRun *runs, uint32_t run_count,
    const uint8_t *text_bytes, uint64_t text_len,
    bool overlay,
    GlyphInst *out, uint32_t start, uint32_t cap,
    ClipRect *clips, uint32_t *clip_count, uint32_t clip_cap, uint32_t frame_clips
) {
    return ui_text_shape_band(t, runs, run_count, text_bytes, text_len, overlay,
        out, start, cap, clips, clip_count, clip_cap, frame_clips, -1);
}

uint32_t ui_text_shape_band(
    UiText *t,
    const TextRun *runs, uint32_t run_count,
    const uint8_t *text_bytes, uint64_t text_len,
    bool overlay,
    GlyphInst *out, uint32_t start, uint32_t cap,
    ClipRect *clips, uint32_t *clip_count, uint32_t clip_cap, uint32_t frame_clips,
    int32_t want_band
) {
    (void)t; (void)runs; (void)run_count; (void)text_bytes; (void)text_len;
    (void)overlay; (void)out; (void)start; (void)cap;
    (void)clips; (void)clip_count; (void)clip_cap; (void)frame_clips; (void)want_band;
    errno = ENOSYS;
    return 0;
}

bool ui_text_take_dirty(UiText *t, uint32_t *y0, uint32_t *y1) {
    (void)t; (void)y0; (void)y1;
    errno = ENOSYS;
    return false;
}

uint32_t ui_text_shape_px(
    UiText *t, const TextRun *runs, uint32_t run_count,
    const uint8_t *text_bytes, uint32_t text_len, float px_scale,
    GlyphInst *out, uint32_t out_base, uint32_t out_cap,
    ClipRect *clips, uint32_t *clip_count, uint32_t clip_cap,
    uint32_t frame_clips
) {
    if (!t || !isfinite(px_scale) || px_scale < 0.25f) return 0u;
    float saved = t->scale;
    t->scale = px_scale;
    uint32_t n = ui_text_shape(t, runs, run_count, text_bytes, text_len, false,
                               out, out_base, out_cap, clips, clip_count, clip_cap, frame_clips);
    t->scale = saved;
    return n;
}

const uint8_t *ui_text_atlas(const UiText *t) {
    (void)t;
    errno = ENOSYS;
    return NULL;
}

bool ui_text_take_color_dirty(UiText *t, uint32_t *y0, uint32_t *y1) {
    (void)t; (void)y0; (void)y1;
    errno = ENOSYS;
    return false;
}

const uint8_t *ui_text_color_atlas(const UiText *t) {
    (void)t;
    errno = ENOSYS;
    return NULL;
}

bool ui_text_font_metrics(UiText *t, float size_pt, uint32_t face, float out[4]) {
    (void)t; (void)size_pt; (void)face; (void)out;
    errno = ENOSYS;
    return false;
}
#endif
