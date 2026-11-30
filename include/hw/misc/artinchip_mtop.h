#ifndef HW_MISC_ARTINCHIP_MTOP_H
#define HW_MISC_ARTINCHIP_MTOP_H

#define TYPE_ARTINCHIP_MTOP "artinchip-mtop"
#define ARTINCHIP_MTOP_PORTS_PER_GROUP 8


void artinchip_mtop_account(void *opaque, unsigned port, bool write,
                            size_t bytes);

#endif
