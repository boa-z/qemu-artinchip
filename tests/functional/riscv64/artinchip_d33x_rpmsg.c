/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <stdint.h>

#define QUEUE_SIZE 32
#define MBOX ((volatile uint32_t *)0x104f1000)
#define RX_RING ((volatile struct vring *)0x401f0000)
#define TX_RING ((volatile struct vring *)0x401f2000)
#define NS_ADDR 53
#define CONSOLE_ADDR 0x400
#define STOP_WORD 0x706f7473
#define MB_FIFO_CSR (0x04 / 4)
#define MB_WRITE_COMPLETE (0x14 / 4)
#define MB_READ_COMPLETE (0x1c / 4)
#define VRING_DESC_F_WRITE 2

struct descriptor {
    uint64_t address;
    uint32_t length;
    uint16_t flags;
    uint16_t next;
};

struct vring {
    struct descriptor desc[QUEUE_SIZE];
    uint16_t avail_flags;
    uint16_t avail_index;
    uint16_t available[QUEUE_SIZE];
    uint8_t padding[4096 - 16 * QUEUE_SIZE - 4 - 2 * QUEUE_SIZE];
    uint16_t used_flags;
    uint16_t used_index;
    struct {
        uint32_t id;
        uint32_t length;
    } used[QUEUE_SIZE];
};

struct message {
    uint32_t source;
    uint32_t destination;
    uint32_t reserved;
    uint16_t length;
    uint16_t flags;
    uint8_t payload[496];
};

static inline void barrier(void)
{
    asm volatile("fence iorw, iorw" ::: "memory");
}

static uint16_t next_id(volatile struct vring *ring)
{
    barrier();
    return ring->available[ring->used_index % QUEUE_SIZE];
}

static void finish(volatile struct vring *ring, uint16_t id, unsigned length)
{
    uint16_t index = ring->used_index;

    ring->used[index % QUEUE_SIZE].id = id;
    ring->used[index % QUEUE_SIZE].length = length;
    barrier();
    ring->used_index = index + 1;
    barrier();
}

static int send_message(uint32_t destination, const volatile void *data,
                        uint16_t length)
{
    const volatile uint8_t *payload = data;
    volatile struct message *reply;
    uint16_t id;

    if (RX_RING->avail_index == RX_RING->used_index) {
        return 0;
    }
    id = next_id(RX_RING);
    if (id >= QUEUE_SIZE || RX_RING->desc[id].flags != VRING_DESC_F_WRITE ||
        RX_RING->desc[id].length < 16U + length) {
        return 0;
    }
    reply = (volatile void *)(uintptr_t)RX_RING->desc[id].address;
    reply->source = CONSOLE_ADDR;
    reply->destination = destination;
    reply->reserved = 0;
    reply->length = length;
    reply->flags = 0;
    for (unsigned index = 0; index < length; index++) {
        reply->payload[index] = payload[index];
    }
    finish(RX_RING, id, 16 + length);
    MBOX[MB_WRITE_COMPLETE] = 0;
    return 1;
}

void run(void)
{
    static const struct {
        char name[32];
        uint32_t address;
        uint32_t flags;
    } service = { "rpmsg-console", CONSOLE_ADDR, 0 };
    int attached = 1;
    int announced = 0;

    for (;;) {
        if ((MBOX[MB_FIFO_CSR] >> 16) & 0xff) {
            uint32_t kick = MBOX[MB_READ_COMPLETE];

            if (kick == STOP_WORD) {
                attached = 0;
                announced = 0;
            } else if (kick == 0) {
                attached = 1;
            }
        }
        if (!attached) {
            continue;
        }
        if (!announced) {
            announced = send_message(NS_ADDR, &service, sizeof(service));
        } else if (TX_RING->avail_index != TX_RING->used_index) {
            uint16_t id = next_id(TX_RING);
            volatile struct message *request;

            if (id >= QUEUE_SIZE || TX_RING->desc[id].flags ||
                TX_RING->desc[id].length < 16) {
                continue;
            }
            request = (volatile void *)(uintptr_t)TX_RING->desc[id].address;
            if (request->destination == CONSOLE_ADDR &&
                request->length <= sizeof(request->payload) &&
                request->length <= TX_RING->desc[id].length - 16 &&
                request->length && request->payload[0] &&
                !send_message(request->source, request->payload,
                              request->length)) {
                continue;
            }
            finish(TX_RING, id, 0);
        }
    }
}

asm(".pushsection .peer_entry,\"ax\"\n"
    ".global _start\n"
    "_start: li sp, 0x401ef000\n"
    "tail run\n"
    ".popsection\n");
