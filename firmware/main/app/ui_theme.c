#include "ui_theme.h"

#define EMBEDDED_SVG(name) \
    extern const uint8_t name##_start[] __asm__("_binary_" #name "_svg_start"); \
    extern const uint8_t name##_end[] __asm__("_binary_" #name "_svg_end")

EMBEDDED_SVG(moonlit_background);
EMBEDDED_SVG(fat_fish);
EMBEDDED_SVG(music_icon);
EMBEDDED_SVG(moonlit_cover);

typedef struct {
    lv_image_dsc_t image;
    const uint8_t *end;
} theme_svg_t;

#define SVG_SOURCE(name, width, height) { \
    .image = { \
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .w = (width), .h = (height)}, \
        .data = name##_start, \
    }, \
    .end = name##_end, \
}

static theme_svg_t background = SVG_SOURCE(moonlit_background, 320, 240);
static theme_svg_t artwork[] = {
    [UI_ART_FISH] = SVG_SOURCE(fat_fish, 148, 100),
    [UI_ART_MUSIC] = SVG_SOURCE(music_icon, 56, 56),
    [UI_ART_COVER] = SVG_SOURCE(moonlit_cover, 64, 64),
};

static lv_obj_t *create_image(lv_obj_t *parent, theme_svg_t *source, int32_t x, int32_t y)
{
    /* EMBED_TXTFILES appends a NUL that is outside the SVG payload. */
    source->image.data_size = (uint32_t)((uintptr_t)source->end -
                                         (uintptr_t)source->image.data - 1);
    lv_obj_t *image = lv_image_create(parent);
    lv_obj_remove_style_all(image);
    lv_obj_set_clickable(image, false);
    lv_obj_set_click_focusable(image, false);
    lv_obj_set_scrollable(image, false);
    lv_obj_set_ignore_layout(image, true);
    lv_image_set_src(image, &source->image);
    lv_obj_set_pos(image, x, y);
    return image;
}

void ui_theme_background(lv_obj_t *parent)
{
    lv_obj_t *image = create_image(parent, &background, 0, 0);
    lv_obj_move_to_index(image, 0);
}

lv_obj_t *ui_theme_art(lv_obj_t *parent, ui_art_t art, int32_t x, int32_t y)
{
    if ((unsigned)art >= sizeof(artwork) / sizeof(artwork[0])) {
        return NULL;
    }
    return create_image(parent, &artwork[art], x, y);
}
