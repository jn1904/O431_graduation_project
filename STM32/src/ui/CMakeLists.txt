# 环境监测仪表盘 UI（LVGL）
#
# 包含页面代码与两份从设计稿子集化出来的中文字体：
#   font_cn_12.c  12px 4bpp  标签/说明（含 ASCII）
#   font_cn_20.c  20px 4bpp  气体状态大字
#
# 字体由 lv_font_conv + Noto Sans SC 生成，只含页面用到的字符（共约 13KB）。
# 加了新中文文案后需要重新生成，命令（在仓库根目录执行）：
#   export npm_config_cache=$(pwd)/.cache/npmcache
#   npx lv_font_conv \
#     --font $ZEPHYR_BASE/../modules/lib/gui/lvgl/tests/src/test_files/fonts/noto/NotoSansSC-Regular.ttf \
#     --symbols "环境监测在线...（把用到的字都列上）" --range 0x20-0x7E \
#     --size 12 --bpp 4 --format lvgl --no-compress \
#     --lv-font-name lv_font_cn_12 --lv-include lvgl.h -o STM32/src/ui/font_cn_12.c
target_sources(app PRIVATE dashboard.cpp font_cn_12.c font_cn_20.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
