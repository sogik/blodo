// Text in alphabets a run's own face lacks (functions in text_linux.c). Each cluster the face has no
// glyphs for is shaped whole with one that does have them, which Fontconfig names the first time a
// letter like it shows up. The text drawn (text_linux.c) and the text measured (wgpu_linux.c) share
// the faces found and the shaping, so both come out equally wide.
#ifndef UI_CHAIN_LINUX_H
#define UI_CHAIN_LINUX_H

#include <stdbool.h>
#include <stdint.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>

#define UI_CHAIN_CAP  32u
#define UI_CHAIN_PATH 1024u

// A font file and the face inside it.
typedef struct {
    char path[UI_CHAIN_PATH];
    int  index;
} UiChainFile;

// One shaped glyph: its id in its face, and its advance and offsets in pixels. `face` is 0 for the
// run's own, or 1 plus the place of another in the chain.
typedef struct {
    uint32_t gid;
    uint32_t cluster;
    float    adv, dx, dy;
    uint32_t face;
    bool     blank;
} UiShaped;

// What shaping needs and keeps from one run to the next. All zeros is empty.
typedef struct {
    hb_buffer_t *whole, *part;
    UiShaped    *glyphs;
    uint32_t     cap;
} UiShaper;

// A face of the chain at the size of the run. `shrink` is what its lengths are multiplied by.
typedef struct {
    hb_font_t *hb;
    FT_Face    ft;
    float      shrink;
} UiChainFont;

// Opens the face at `at` of the chain at the size `who` is shaping with.
typedef bool (*UiChainOpen)(void *who, uint32_t at, UiChainFont *out);

bool               ui_shaper_init(UiShaper *sh);
void               ui_shaper_release(UiShaper *sh);
// Shapes `len` bytes with `own` and, where it falls short, with the faces `open` gives. Answers how
// many of `sh->glyphs` there are, in the order they are drawn from left to right: the whole reads
// that way, and Arabic or Hebrew inside it the other.
uint32_t           ui_shape_run(UiShaper *sh, hb_font_t *own, FT_Face ft, UiChainOpen open, void *who, const uint8_t *s, uint32_t len);
// The file at `at`, which stays the same once a glyph has named it.
const UiChainFile *ui_chain_file(uint32_t at);
// Sets the size in quarters of a pixel. A face of bitmaps, as those of colour emoji are, takes its
// nearest size and says in `shrink` how much smaller it should be. False if it can do neither.
bool               ui_chain_size(FT_Face face, uint32_t px_q4, float *shrink);

#endif
