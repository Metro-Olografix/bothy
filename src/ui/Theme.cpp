#include "Theme.h"

namespace bothy::ui::theme {

const lv_font_t* const kFontSmall = &lv_font_montserrat_12;
const lv_font_t* const kFontBody = &lv_font_montserrat_14;
const lv_font_t* const kFontTitle = &lv_font_montserrat_20;
const lv_font_t* const kFontHuge = &lv_font_montserrat_48;

static lv_style_t s_screen;

void init(lv_disp_t* disp) {
    lv_theme_t* th = lv_theme_mono_init(disp, false /* white background */, kFontBody);
    lv_disp_set_theme(disp, th);

    lv_style_init(&s_screen);
    lv_style_set_bg_color(&s_screen, paper());
    lv_style_set_bg_opa(&s_screen, LV_OPA_COVER);
    lv_style_set_text_color(&s_screen, ink());
    lv_style_set_text_font(&s_screen, kFontBody);
    lv_style_set_pad_all(&s_screen, 0);
    lv_style_set_border_width(&s_screen, 0);
}

lv_obj_t* createScreen() {
    lv_obj_t* scr = lv_obj_create(nullptr);
    lv_obj_remove_style_all(scr);
    lv_obj_add_style(scr, &s_screen, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    return scr;
}

}  // namespace bothy::ui::theme
