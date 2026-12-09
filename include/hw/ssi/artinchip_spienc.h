#ifndef HW_SSI_ARTINCHIP_SPIENC_H
#define HW_SSI_ARTINCHIP_SPIENC_H

#include "qom/object.h"

#define TYPE_ARTINCHIP_SPIENC "artinchip-spienc"
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipSPIEncState, ARTINCHIP_SPIENC)

bool artinchip_spienc_xip_begin(ArtInChipSPIEncState *s);
uint8_t artinchip_spienc_xip_byte(ArtInChipSPIEncState *s, uint32_t address,
                                 uint8_t value);
void artinchip_spienc_xip_end(ArtInChipSPIEncState *s);
bool artinchip_spienc_next(ArtInChipSPIEncState *s, unsigned bus,
                           uint8_t *mask);
void artinchip_spienc_byte_done(ArtInChipSPIEncState *s, bool receive,
                                uint8_t raw);

#endif
