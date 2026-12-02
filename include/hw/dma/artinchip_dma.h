/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef HW_DMA_ARTINCHIP_DMA_H
#define HW_DMA_ARTINCHIP_DMA_H

#define TYPE_ARTINCHIP_DMA "artinchip-dma"

void artinchip_dma_set_port(DeviceState *dev, unsigned port,
                           hwaddr rx_addr, hwaddr tx_addr);
void artinchip_dma_connect_fifo(DeviceState *dma, unsigned port,
                                DeviceState *device, hwaddr rx, hwaddr tx);
typedef void (*ArtInChipDMAAccount)(void *opaque, unsigned port,
                                    bool write, size_t bytes);
void artinchip_dma_set_accounting(DeviceState *dev, ArtInChipDMAAccount cb,
                                 void *opaque, unsigned port);

#endif
