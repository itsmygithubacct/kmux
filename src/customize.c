/* SPDX-License-Identifier: MIT */
#include "choose.h"
static bool open(KmPane *p, KmItem *item, const KmScope *target, KmArgs *args) { (void)p; (void)target; (void)args; km_item_error(item,"customize-mode: not implemented in kmux yet"); return false; }
const KmMode km_customize_mode={.name="options-mode",.open=open};
