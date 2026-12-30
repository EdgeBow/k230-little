SET(SOURCES screens/ui_Screen1.c
    ui_theme_manager.c
    ui_themes.c
    ui.c
    components/ui_comp_hook.c
    ui_helpers.c
    ui_events.c
    images/ui_img_cha2_png.c
    images/ui_img_whitegears2_png.c
    images/ui_img_zuojiantou_png.c
    images/ui_img_youjiantou_png.c
    images/ui_img_daochu_png.c
    images/ui_img_shanchu1_png.c
    images/ui_img_whitegears1_png.c
    images/ui_img_ren_png.c
    fonts/ui_font_AlibabaPuHuiTi30.c
    fonts/ui_font_AlibabaPuHuiTi40.c
    fonts/ui_font_AlibabaPuHuiTi46.c)

add_library(ui ${SOURCES})
