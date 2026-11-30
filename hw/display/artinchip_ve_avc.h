#ifndef HW_DISPLAY_ARTINCHIP_VE_AVC_H
#define HW_DISPLAY_ARTINCHIP_VE_AVC_H

#define AVC_RESET              0x100
#define AVC_SPS                0x104
#define AVC_PPS                0x108
#define AVC_SLICE              0x10c
#define AVC_DEBLOCK            0x110
#define AVC_WEIGHT             0x114
#define AVC_WEIGHT_PRED        0x118
#define AVC_SCALING            0x11c
#define AVC_QP                 0x120
#define AVC_CONTROL            0x124
#define AVC_STATUS             0x128
#define AVC_MB_COUNT           0x12c
#define AVC_INPUT_VALID        0x130
#define AVC_INPUT_START        0x134
#define AVC_INPUT_END          0x138
#define AVC_INPUT_OFFSET       0x13c
#define AVC_INPUT_BITS         0x140
#define AVC_REF_LIST           0x144
#define AVC_OUTPUT_CONFIG      0x24c
#define AVC_OUTPUT_FRAME       0x250
#define AVC_INPUT_WORDS        ((AVC_INPUT_BITS - AVC_INPUT_VALID) / 4 + 1)
#define AVC_PARAMS_WORDS       ((AVC_QP - AVC_SPS) / 4 + 1)
#define AVC_SCALING_BYTES      224
#define AVC_WEIGHT_WORDS       (2 * 3 * 32)
#define AVC_REF_ENTRIES        32
#define AVC_IRQ_FLAGS          MAKE_64BIT_MASK(16, 3)
#define AVC_DONE               BIT(16)
#define AVC_ERROR              BIT(18)
#define AVC_DONE_ENABLE        BIT(3)
#define AVC_ERROR_ENABLE       BIT(4)
#define AVC_EPTB               BIT(13)
#define AVC_START              BIT(31)
#define AVC_VALID              BIT(31)
#define AVC_FIRST_LAST         (BIT(0) | BIT(1))

typedef struct ArtInChipVEAVC {
    uint32_t params[AVC_PARAMS_WORDS];
    uint8_t scaling[AVC_SCALING_BYTES];
    uint32_t output_config;
    uint32_t output_frame;
    uint32_t list0_head;
    uint32_t weights[AVC_WEIGHT_WORDS];
    uint32_t ref_entries[AVC_REF_ENTRIES - 1];
} ArtInChipVEAVC;

#ifdef CONFIG_ARTINCHIP_VE_AVC
unsigned artinchip_ve_decode_pcm_slice(uint32_t sps, const uint32_t *input,
                                      const uint32_t *pic, unsigned first);
unsigned artinchip_ve_decode_avc(const ArtInChipVEAVC *avc,
                                const uint32_t *input, uint32_t control,
                                const uint32_t *pic);
#endif

#endif

/* SPDX-License-Identifier: GPL-2.0-or-later */
