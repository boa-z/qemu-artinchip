/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_BLOCK_W25N01GV_H
#define HW_BLOCK_W25N01GV_H

#include "hw/core/qdev.h"

#define TYPE_W25N01GV "w25n01gv"

#define W25N01GV_DATA_BYTES 2048
#define W25N01GV_OOB_BYTES 64
#define W25N01GV_PAGE_BYTES (W25N01GV_DATA_BYTES + W25N01GV_OOB_BYTES)
#define W25N01GV_PAGES_PER_BLOCK 64
#define W25N01GV_PAGE_COUNT (1024 * W25N01GV_PAGES_PER_BLOCK)

bool w25n01gv_read_media_page(DeviceState *dev, uint32_t row,
                             uint8_t page[W25N01GV_PAGE_BYTES]);

#endif
