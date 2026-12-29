// Only build the bundled TJpgDec core. The LVGL file decoder has a separate
// workspace on the call stack and needs MEMFS for network images.
#ifndef TELA_SUPPORT_JPEG
#define TELA_SUPPORT_JPEG 1
#endif
#if TELA_SUPPORT_JPEG && !defined(LVGL_MOCK_ENABLED)
#include "../../lib/lvgl/src/lv_conf_internal.h"
#if !LV_USE_TJPGD
#undef LV_USE_TJPGD
#define LV_USE_TJPGD 1
#include "../../lib/lvgl/src/libs/tjpgd/tjpgd.c"
#endif
#endif
