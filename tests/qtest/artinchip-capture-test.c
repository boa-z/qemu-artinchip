/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/sockets.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define D13X_MACHINE "artinchip-d13x-d133cbv-nor"
#define D12P_MACHINE "artinchip-d12p-d126-demo124-nor"
#define D33X_MACHINE "artinchip-d33x-demo"
#define PWMCS_CMU 0x18020814
#define D13X_CAP 0x18201000
#define D13X_CAP_IRQ 0x1820f00c
#define D13X_CAP_CLOCK 0x1820f024
#define D13X_CAP_PENDING (0x20801000 + 4 * 26)
#define D12P_CAP 0x11041000
#define D12P_CAP_IRQ 0x1104f00c
#define D12P_CAP_CLOCK 0x1104f024
#define D12P_CAP_PENDING(index) (0x20801000 + 4 * (113 + (index)))
#define D12P_CAP_GATES (BIT(24) | BIT(21))
#define DVP 0x18830000
#define DVP_CMU 0x18020890
#define DVP_ISTA (DVP + 0x104)
#define DVP_DONE BIT(1)
#define DVP_LINE BIT(2)
#define DVP_FULL BIT(3)
#define DVP_ERROR BIT(6)
#define DVP_UPDATE BIT(7)

static void migrate(QTestState *source, QTestState *target)
{
    g_autofree char *directory = g_dir_make_tmp("aic-capture-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(directory, "migration", NULL);
    g_autofree char *uri = g_strdup_printf("unix:%s", path);
    bool complete = false;

    g_assert_nonnull(directory);
    qtest_qmp_assert_success(target, "{'execute':'migrate-incoming',"
                             "'arguments':{'uri':%s}}", uri);
    qtest_qmp_assert_success(source, "{'execute':'migrate',"
                             "'arguments':{'uri':%s}}", uri);
    for (unsigned attempt = 0; attempt < 300 && !complete; attempt++) {
        QDict *reply = qtest_qmp_assert_success_ref(target,
                                     "{'execute':'query-migrate'}");
        const char *status = qdict_get_try_str(reply, "status");

        g_assert_cmpstr(status, !=, "failed");
        g_assert_cmpstr(status, !=, "cancelled");
        complete = g_strcmp0(status, "completed") == 0;
        qobject_unref(reply);
        if (!complete) {
            g_usleep(50000);
        }
    }
    g_assert_true(complete);
    unlink(path);
    g_assert_cmpint(rmdir(directory), ==, 0);
}

static void setup_cap(QTestState *qts, uint32_t channel, uint32_t mode,
                      uint32_t irq_enable)
{
    qtest_writel(qts, channel + 0x18, BIT(8) | mode);
    qtest_writel(qts, channel + 0x20, irq_enable);
    qtest_writel(qts, channel + 0x1c, BIT(4));
}

static void d13x_pin(QTestState *qts, unsigned index, int level)
{
    qtest_set_irq_in(qts, "/machine/soc/gpio", "pin-in", 70 + index, level);
}

static void d12p_pin(QTestState *qts, unsigned index, int level)
{
    qtest_set_irq_in(qts, "/machine/soc/cap", "capture-in", index, level);
}

static void setup_d13x_clock(QTestState *qts)
{
    qtest_writel(qts, 0x18020004, 0x80151800);
    qtest_writel(qts, 0x18020240, 5);
    qtest_writel(qts, PWMCS_CMU, 0x3100);
}

static void test_d13x_cap(void)
{
    QTestState *qts = qtest_init("-M " D13X_MACHINE " -bios none");

    g_assert_cmphex(qtest_readl(qts, D13X_CAP + 0xfc), ==, 0);
    setup_d13x_clock(qts);
    qtest_writel(qts, D13X_CAP_CLOCK, 0xff);
    g_assert_cmphex(qtest_readl(qts, D13X_CAP_CLOCK), ==, 0x3f);
    for (unsigned index = 0; index < 6; index++) {
        uint32_t channel = D13X_CAP + 0x100 * index;

        g_assert_cmphex(qtest_readl(qts, channel + 0xfc), ==, 0x100);
        setup_cap(qts, channel, BIT(2), BIT(1) | BIT(2));
        d13x_pin(qts, index, 1);
        g_assert_cmphex(qtest_readl(qts, channel + 0x08), ==, 0);
        d13x_pin(qts, index, 0);
        qtest_writel(qts, 0x18700298 + 4 * index, 3);
    }
    for (unsigned index = 0; index < 6; index++) {
        uint32_t channel = D13X_CAP + 0x100 * index;

        qtest_clock_step(qts, 70);
        d13x_pin(qts, index, 1);
        g_assert_cmpuint(qtest_readl(qts, channel + 0x08), ==, 7 * (index + 1));
        g_assert_cmphex(qtest_readl(qts, D13X_CAP_IRQ), ==, BIT(index + 1) - 1);
    }
    g_assert_cmpuint(qtest_readb(qts, D13X_CAP_PENDING), ==, 1);
    for (unsigned index = 0; index < 6; index++) {
        qtest_writel(qts, D13X_CAP + 0x100 * index + 0x28, BIT(1));
        g_assert_cmpuint(qtest_readb(qts, D13X_CAP_PENDING), ==, index < 5);
    }
    qtest_clock_step(qts, 50);
    d13x_pin(qts, 5, 0);
    g_assert_cmpuint(qtest_readl(qts, D13X_CAP + 0x50c), ==, 47);
    qtest_writel(qts, PWMCS_CMU, 0x3000);
    qtest_clock_step(qts, 500);
    g_assert_cmpuint(qtest_readl(qts, D13X_CAP + 0x500), ==, 47);
    g_assert_cmpuint(qtest_readb(qts, D13X_CAP_PENDING), ==, 0);
    qtest_writel(qts, PWMCS_CMU, 0x3100);
    g_assert_cmpuint(qtest_readb(qts, D13X_CAP_PENDING), ==, 1);
    qtest_writel(qts, PWMCS_CMU, 0x1100);
    qtest_writel(qts, PWMCS_CMU, 0x3100);
    g_assert_cmpuint(qtest_readl(qts, D13X_CAP + 0x50c), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, D13X_CAP_CLOCK), ==, 0);
    g_assert_cmpuint(qtest_readb(qts, D13X_CAP_PENDING), ==, 0);
    qtest_quit(qts);
}

static void test_d13x_cap_migration(void)
{
    QTestState *source = qtest_init("-M " D13X_MACHINE " -bios none");
    QTestState *target = qtest_init("-M " D13X_MACHINE " -bios none "
                                    "-incoming defer");
    uint32_t channel = D13X_CAP + 0x500;
    int64_t source_time;

    setup_d13x_clock(source);
    qtest_writel(source, D13X_CAP_CLOCK, BIT(5));
    qtest_writel(source, 0x18700298 + 4 * 5, 3);
    setup_cap(source, channel, BIT(2), BIT(1) | BIT(2));
    qtest_writel(source, channel, 7);
    qtest_clock_step(source, 250);
    d13x_pin(source, 5, 1);
    g_assert_cmpuint(qtest_readl(source, channel + 0x08), ==, 32);
    qtest_writel(source, channel + 0x30, 0x102);
    source_time = qtest_clock_step(source, 100);
    d13x_pin(source, 5, 0);
    g_assert_cmpuint(qtest_readl(source, channel + 0x0c), ==, 0);

    migrate(source, target);
    g_assert_cmpuint(qtest_readl(target, channel + 0x08), ==, 32);
    g_assert_cmphex(qtest_readl(target, D13X_CAP_IRQ), ==, BIT(5));
    g_assert_cmpuint(qtest_readb(target, D13X_CAP_PENDING), ==, 1);
    qtest_writel(target, channel + 0x28, BIT(1));
    qtest_clock_set(target, source_time + 20);
    g_assert_cmpuint(qtest_readl(target, channel + 0x0c), ==, 0);
    g_assert_cmpuint(qtest_readb(target, D13X_CAP_PENDING), ==, 0);
    qtest_clock_step(target, 20);
    g_assert_cmpuint(qtest_readl(target, channel + 0x0c), ==, 46);
    g_assert_cmpuint(qtest_readb(target, D13X_CAP_PENDING), ==, 1);
    qtest_quit(target);
    qtest_quit(source);
}

static void test_d13x_cap_timer(void)
{
    QTestState *source = qtest_init("-M " D13X_MACHINE " -bios none");
    QTestState *target = qtest_init("-M " D13X_MACHINE " -bios none "
                                    "-incoming defer");
    int64_t start;

    setup_d13x_clock(source);
    qtest_writel(source, D13X_CAP_CLOCK, BIT(0));
    setup_cap(source, D13X_CAP, 0, 0);
    qtest_writel(source, D13X_CAP + 0x20, BIT(5));
    qtest_writel(source, D13X_CAP, UINT32_MAX - 2);
    qtest_clock_step(source, 29);
    g_assert_cmpuint(qtest_readb(source, D13X_CAP_PENDING), ==, 0);
    qtest_clock_step(source, 1);
    g_assert_cmpuint(qtest_readl(source, D13X_CAP), ==, 0);
    g_assert_cmphex(qtest_readl(source, D13X_CAP + 0x24), ==, BIT(5) | 1);
    g_assert_cmpuint(qtest_readb(source, D13X_CAP_PENDING), ==, 1);
    qtest_writel(source, D13X_CAP + 0x28, BIT(5));
    g_assert_cmpuint(qtest_readb(source, D13X_CAP_PENDING), ==, 0);
    qtest_clock_step(source, 20);
    g_assert_cmpuint(qtest_readl(source, D13X_CAP), ==, 2);

    qtest_writel(source, D13X_CAP + 0x1c, BIT(9));
    qtest_writel(source, D13X_CAP + 0x08, 12);
    qtest_writel(source, D13X_CAP + 0x0c, 5);
    qtest_writel(source, D13X_CAP + 0x20, BIT(6) | BIT(7));
    qtest_writel(source, D13X_CAP, 0);
    qtest_writel(source, D13X_CAP + 0x1c, BIT(9) | BIT(4));
    start = qtest_clock_step(source, 40);
    g_assert_cmpuint(qtest_readl(source, D13X_CAP), ==, 4);
    g_assert_cmpuint(qtest_readb(source, D13X_CAP_PENDING), ==, 0);
    qtest_writel(source, D13X_CAP + 0x10, 20);
    qtest_writel(source, D13X_CAP + 0x14, 9);
    g_assert_cmpuint(qtest_readl(source, D13X_CAP + 0x08), ==, 12);
    g_assert_cmpuint(qtest_readl(source, D13X_CAP + 0x0c), ==, 5);

    migrate(source, target);
    qtest_clock_set(target, start + 10);
    g_assert_cmphex(qtest_readl(target, D13X_CAP + 0x24), ==, BIT(7) | 1);
    g_assert_cmpuint(qtest_readb(target, D13X_CAP_PENDING), ==, 1);
    qtest_writel(target, D13X_CAP + 0x28, BIT(7));
    qtest_clock_step(target, 69);
    g_assert_cmpuint(qtest_readb(target, D13X_CAP_PENDING), ==, 0);
    qtest_clock_step(target, 1);
    g_assert_cmpuint(qtest_readl(target, D13X_CAP), ==, 0);
    g_assert_cmphex(qtest_readl(target, D13X_CAP + 0x24), ==, BIT(6) | 1);
    g_assert_cmpuint(qtest_readb(target, D13X_CAP_PENDING), ==, 1);
    g_assert_cmpuint(qtest_readl(target, D13X_CAP + 0x08), ==, 20);
    g_assert_cmpuint(qtest_readl(target, D13X_CAP + 0x0c), ==, 9);
    qtest_writel(target, D13X_CAP + 0x14, 15);
    qtest_clock_step(target, 90);
    g_assert_cmphex(qtest_readl(target, D13X_CAP + 0x24), ==,
                    BIT(6) | BIT(7) | 1);
    qtest_writel(target, D13X_CAP_CLOCK, 0);
    qtest_clock_step(target, 200);
    g_assert_cmpuint(qtest_readl(target, D13X_CAP + 0x0c), ==, 9);
    qtest_writel(target, D13X_CAP_CLOCK, 1);
    qtest_clock_step(target, 110);
    g_assert_cmpuint(qtest_readl(target, D13X_CAP + 0x0c), ==, 15);
    g_assert_cmpuint(qtest_readl(target, D13X_CAP + 0x08), ==, 20);
    qtest_writel(target, D13X_CAP_CLOCK, 3);
    qtest_writel(target, D13X_CAP + 0x11c, BIT(9));
    qtest_writel(target, D13X_CAP + 0x108, 20);
    qtest_writel(target, D13X_CAP + 0x100, 0);
    qtest_writel(target, D13X_CAP + 0x11c, BIT(9) | BIT(4));
    for (unsigned step = 0; step < 10; step++) {
        qtest_clock_step(target, 1);
        qtest_writel(target, D13X_CAP + 0x14, 8);
    }
    g_assert_cmpuint(qtest_readl(target, D13X_CAP), ==, 1);
    g_assert_cmpuint(qtest_readl(target, D13X_CAP + 0x100), ==, 1);
    qtest_writel(target, PWMCS_CMU, 0x1100);
    qtest_writel(target, PWMCS_CMU, 0x3100);
    g_assert_cmpuint(qtest_readb(target, D13X_CAP_PENDING), ==, 0);
    g_assert_cmpuint(qtest_readl(target, D13X_CAP + 0x08), ==, 0);
    qtest_quit(target);
    qtest_quit(source);
}

static void test_d12p_cap(void)
{
    QTestState *qts = qtest_init("-M " D12P_MACHINE " -bios none");

    qtest_writel(qts, PWMCS_CMU, D12P_CAP_GATES);
    qtest_writel(qts, D12P_CAP_CLOCK, 0xff);
    g_assert_cmphex(qtest_readl(qts, D12P_CAP_CLOCK), ==, 3);
    for (unsigned index = 0; index < 2; index++) {
        setup_cap(qts, D12P_CAP + 0x100 * index, BIT(6) | BIT(2) | BIT(1),
                  BIT(4));
    }
    for (unsigned edge = 0; edge < 5; edge++) {
        qtest_clock_step(qts, 1000);
        if (edge < 4) {
            d12p_pin(qts, 0, !(edge & 1));
        }
        if (edge > 0) {
            d12p_pin(qts, 1, edge & 1);
        }
        g_assert_cmpuint(qtest_readb(qts, D12P_CAP_PENDING(0)), ==, edge >= 3);
        g_assert_cmpuint(qtest_readb(qts, D12P_CAP_PENDING(1)), ==, edge == 4);
    }
    g_assert_cmphex(qtest_readl(qts, D12P_CAP_IRQ), ==, 3);
    for (unsigned index = 0; index < 2; index++) {
        uint32_t channel = D12P_CAP + 0x100 * index;

        for (unsigned latch = 0; latch < 3; latch++) {
            g_assert_cmpuint(qtest_readl(qts, channel + 0x0c + 4 * latch),
                             ==, 12 * (latch + 1));
        }
    }
    qtest_writel(qts, D12P_CAP + 0x28, BIT(4));
    g_assert_cmphex(qtest_readl(qts, D12P_CAP_IRQ), ==, 2);
    qtest_writel(qts, PWMCS_CMU, D12P_CAP_GATES & ~BIT(21));
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readb(qts, D12P_CAP_PENDING(1)), ==, 0);
    qtest_writel(qts, PWMCS_CMU, D12P_CAP_GATES);
    g_assert_cmpuint(qtest_readb(qts, D12P_CAP_PENDING(1)), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, D12P_CAP + 0x100), ==, 36);
    qtest_writel(qts, PWMCS_CMU, D12P_CAP_GATES & ~BIT(24));
    qtest_writel(qts, PWMCS_CMU, D12P_CAP_GATES);
    g_assert_cmphex(qtest_readl(qts, D12P_CAP_CLOCK), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, D12P_CAP + 0x114), ==, 0);
    g_assert_cmpuint(qtest_readb(qts, D12P_CAP_PENDING(1)), ==, 0);
    qtest_quit(qts);
}

static void test_d12p_cap_migration(void)
{
    QTestState *source = qtest_init("-M " D12P_MACHINE " -bios none");
    QTestState *target = qtest_init("-M " D12P_MACHINE " -bios none "
                                    "-incoming defer");
    uint32_t channel = D12P_CAP + 0x100;
    int64_t source_time;

    qtest_writel(source, PWMCS_CMU, D12P_CAP_GATES);
    qtest_writel(source, 0x18020fe8, 0xa1c00000);
    qtest_writel(source, 0x18020000, BIT(20) | BIT(16) | (24 << 8));
    qtest_writel(source, 0x18020fe8, 0xa1c00180);
    qtest_writel(source, 0x18020180, BIT(12) | 2);
    qtest_writel(source, D12P_CAP_CLOCK, BIT(1));
    setup_cap(source, channel, BIT(2), BIT(1) | BIT(2));
    qtest_clock_step(source, 1000);
    d12p_pin(source, 1, 1);
    g_assert_cmpuint(qtest_readl(source, channel + 0x08), ==, 100);
    qtest_writel(source, channel + 0x30, 0x102);
    source_time = qtest_clock_step(source, 1000);
    d12p_pin(source, 1, 0);
    g_assert_cmpuint(qtest_readl(source, channel + 0x0c), ==, 0);

    migrate(source, target);
    g_assert_cmpuint(qtest_readl(target, channel + 0x08), ==, 100);
    g_assert_cmphex(qtest_readl(target, D12P_CAP_IRQ), ==, BIT(1));
    g_assert_cmpuint(qtest_readb(target, D12P_CAP_PENDING(1)), ==, 1);
    qtest_writel(target, channel + 0x28, BIT(1));
    qtest_clock_set(target, source_time + 20);
    g_assert_cmpuint(qtest_readl(target, channel + 0x0c), ==, 0);
    g_assert_cmpuint(qtest_readb(target, D12P_CAP_PENDING(1)), ==, 0);
    qtest_clock_step(target, 20);
    g_assert_cmpuint(qtest_readl(target, channel + 0x0c), ==, 204);
    g_assert_cmpuint(qtest_readb(target, D12P_CAP_PENDING(1)), ==, 1);
    g_assert_cmpuint(qtest_readb(target, D12P_CAP_PENDING(0)), ==, 0);
    qtest_quit(target);
    qtest_quit(source);
}

typedef struct DVPMachine {
    const char *name;
    uint32_t memory;
    bool port_config;
} DVPMachine;

static uint32_t dvp_gates(const DVPMachine *machine)
{
    return 0x01530000 | (machine->port_config ? 2 : 0);
}

static void dvp_destination(QTestState *qts, uint32_t luma, uint32_t chroma)
{
    qtest_writel(qts, DVP + 0x140, luma);
    qtest_writel(qts, DVP + 0x144, chroma);
    qtest_writel(qts, DVP + 0x13c, 1);
}

static void setup_dvp(QTestState *qts, const DVPMachine *machine)
{
    qtest_writel(qts, DVP + 0x138, 1);
    g_assert_cmphex(qtest_readl(qts, DVP + 0x138), ==, 0);
    if (machine->port_config) {
        qtest_writel(qts, 0x18020f10, BIT(16) | BIT(18) | (49 << 8));
    }
    qtest_writel(qts, DVP_CMU, dvp_gates(machine));
    if (machine->port_config) {
        qtest_writel(qts, 0x20000000 + 131 * 4, 1);
        qtest_writel(qts, 0x20002010, BIT(131 % 32));
        qtest_writel(qts, DVP, BIT(2) | BIT(0));
        qtest_writel(qts, DVP + 0x04, 0x22201);
        qtest_writel(qts, DVP + 0x130, BIT(31) | 3);
    } else {
        qtest_writel(qts, DVP, 0x222d);
    }
    qtest_writel(qts, DVP + 0x100, DVP_LINE | DVP_DONE | DVP_ERROR | DVP_FULL);
    qtest_writel(qts, DVP + 0x120, 7 << 16);
    qtest_writel(qts, DVP + 0x128, 1 << 16);
    qtest_writel(qts, DVP + 0x150, 8);
    qtest_writel(qts, DVP + 0x154, 8);
    dvp_destination(qts, machine->memory, machine->memory + 0x1000);
    g_assert_cmphex(qtest_readl(qts, DVP_ISTA), ==, DVP_UPDATE);
    qtest_writel(qts, DVP_ISTA, DVP_UPDATE);
    qtest_writel(qts, DVP + 0x138, 1);
}

static void dvp_ack_irq(QTestState *qts, const DVPMachine *machine,
                        uint32_t flags)
{
    uint32_t claim = 0x20200004;
    uint32_t pending = 0x20801000 + 4 * 57;

    if (machine->port_config) {
        g_assert_cmpuint(qtest_readl(qts, claim), ==, 131);
    } else {
        g_assert_cmpuint(qtest_readb(qts, pending), ==, 1);
        g_assert_cmphex(qtest_readl(qts, DVP + 0x0c), ==, 1);
        qtest_writel(qts, DVP + 0x0c, 1);
        g_assert_cmphex(qtest_readl(qts, DVP + 0x0c), ==, 0);
    }
    qtest_writel(qts, DVP_ISTA, flags);
    if (machine->port_config) {
        qtest_writel(qts, claim, 131);
        g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    } else {
        g_assert_cmpuint(qtest_readb(qts, pending), ==, 0);
    }
}

static void dvp_wait_status(QTestState *qts, uint32_t status)
{
    for (unsigned retry = 0; retry < 1000; retry++) {
        if (qtest_readl(qts, DVP_ISTA) & status) {
            break;
        }
        g_usleep(1000);
    }
    g_assert_cmphex(qtest_readl(qts, DVP_ISTA), ==, status);
}

static void dvp_send_frame(QTestState *qts, int fd, uint32_t status,
                           bool busy)
{
    static const uint8_t pixels[] = {
        0x21, 0x11, 0x41, 0x12, 0x22, 0x13, 0x42, 0x14,
        0x31, 0x15, 0x51, 0x16, 0x32, 0x17, 0x52, 0x18,
    };
    uint8_t frame[sizeof(pixels)];

    if (busy) {
        memset(frame, 0x99, sizeof(frame));
    } else {
        memcpy(frame, pixels, sizeof(frame));
    }
    g_assert_cmpint(send(fd, frame, sizeof(frame), 0), ==, sizeof(frame));
    dvp_wait_status(qts, status);
}

static void test_dvp_capture(gconstpointer opaque)
{
    const DVPMachine *machine = opaque;
    uint32_t luma = machine->memory;
    uint32_t chroma = luma + 0x1000;
    uint32_t next_luma = luma + 0x2000;
    uint32_t next_chroma = luma + 0x3000;
    g_autofree char *directory = g_dir_make_tmp("aic-dvp-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(directory, "video", NULL);
    QTestState *qts = qtest_initf(
        "-M %s -bios none -nic none "
        "-chardev socket,id=video,path=%s,server=on,wait=off "
        "-device digital-video-input,chardev=video,sink=/machine/soc/dvp,"
        "encoding=bt656,width=4,height=2", machine->name, path);
    int fd = unix_connect(path, NULL);
    uint8_t padding[16];

    g_assert_cmpint(fd, >=, 0);
    memset(padding, 0x5a, sizeof(padding));
    for (unsigned index = 0; index < 4; index++) {
        qtest_memwrite(qts, luma + 0x1000 * index, padding, sizeof(padding));
    }
    setup_dvp(qts, machine);
    dvp_send_frame(qts, fd, DVP_LINE, false);
    g_assert_cmphex(qtest_readl(qts, luma), ==, 0x14131211);
    g_assert_cmphex(qtest_readl(qts, luma + 4), ==, 0x5a5a5a5a);
    g_assert_cmphex(qtest_readl(qts, luma + 8), ==, 0x18171615);
    g_assert_cmphex(qtest_readl(qts, chroma), ==, 0x42224121);
    g_assert_cmphex(qtest_readl(qts, chroma + 4), ==, 0x5a5a5a5a);
    dvp_ack_irq(qts, machine, DVP_LINE);
    dvp_destination(qts, next_luma, next_chroma);
    g_assert_cmphex(qtest_readl(qts, DVP + 0x158), ==, luma);
    dvp_send_frame(qts, fd, DVP_FULL, true);
    g_assert_cmphex(qtest_readl(qts, luma), ==, 0x14131211);
    g_assert_cmphex(qtest_readl(qts, next_luma), ==, 0x5a5a5a5a);
    dvp_ack_irq(qts, machine, DVP_FULL);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DVP_ISTA), ==, DVP_DONE | DVP_UPDATE);
    g_assert_cmphex(qtest_readl(qts, DVP + 0x158), ==, next_luma);
    dvp_ack_irq(qts, machine, DVP_DONE | DVP_UPDATE);
    dvp_send_frame(qts, fd, DVP_LINE, false);
    g_assert_cmphex(qtest_readl(qts, next_luma), ==, 0x14131211);
    g_assert_cmphex(qtest_readl(qts, next_chroma), ==, 0x42224121);
    dvp_ack_irq(qts, machine, DVP_LINE);
    qtest_clock_step(qts, 1000000);
    dvp_ack_irq(qts, machine, DVP_DONE);

    qtest_memwrite(qts, luma, padding, sizeof(padding));
    dvp_destination(qts, luma, DVP);
    qtest_writel(qts, DVP_ISTA, DVP_UPDATE);
    dvp_send_frame(qts, fd, DVP_ERROR, false);
    g_assert_cmphex(qtest_readl(qts, luma), ==, 0x5a5a5a5a);
    dvp_ack_irq(qts, machine, DVP_ERROR);
    if (!machine->port_config) {
        qtest_writel(qts, DVP, 0x322d);
        dvp_send_frame(qts, fd, DVP_LINE, false);
        g_assert_cmphex(qtest_readl(qts, luma), ==, 0x14131211);
        g_assert_cmphex(qtest_readl(qts, DVP + 0x14c), ==, 0);
        dvp_ack_irq(qts, machine, DVP_LINE);
    }

    qtest_writel(qts, DVP_CMU, dvp_gates(machine) & ~BIT(24));
    g_assert_cmphex(qtest_readl(qts, DVP), ==, 0);
    qtest_writel(qts, DVP_CMU, dvp_gates(machine));
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DVP + 0x138), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DVP_ISTA), ==, 0);
    close(fd);
    qtest_quit(qts);
    unlink(path);
    g_assert_cmpint(rmdir(directory), ==, 0);
}

static void test_dvp_migration(gconstpointer opaque)
{
    const DVPMachine *machine = opaque;
    QTestState *source = qtest_initf("-M %s -bios none -nic none", machine->name);
    QTestState *target = qtest_initf("-M %s -bios none -nic none -incoming defer",
                                     machine->name);
    uint32_t luma = machine->memory;
    uint32_t chroma = luma + 0x1000;

    setup_dvp(source, machine);
    qtest_writel(source, luma, 0x5a5a5a5a);
    migrate(source, target);
    g_assert_cmphex(qtest_readl(target, luma), ==, 0x5a5a5a5a);
    g_assert_cmphex(qtest_readl(target, DVP + 0x138), ==, 1);
    g_assert_cmphex(qtest_readl(target, DVP + 0x158), ==, luma);
    g_assert_cmphex(qtest_readl(target, DVP + 0x15c), ==, chroma);
    g_assert_cmphex(qtest_readl(target, DVP_ISTA), ==, 0);
    dvp_destination(target, luma + 0x2000, chroma + 0x2000);
    g_assert_cmphex(qtest_readl(target, DVP + 0x158), ==, luma + 0x2000);
    qtest_clock_step(target, 1000000);
    g_assert_cmphex(qtest_readl(target, DVP_ISTA), ==, DVP_UPDATE);
    qtest_quit(target);
    qtest_quit(source);
}

static QTestState *dvp_camera(const DVPMachine *machine, const char *path,
                              bool incoming)
{
    return qtest_initf("-M %s -bios none -nic none "
                       "-chardev socket,id=video,path=%s,server=on,wait=off "
                       "-device digital-video-input,chardev=video,"
                       "sink=/machine/soc/dvp,encoding=bt656,width=4,height=2 %s",
                       machine->name, path, incoming ? "-incoming defer" : "");
}

static void test_dvp_stream_migration(gconstpointer opaque)
{
    const DVPMachine *machine = opaque;
    g_autofree char *directory = g_dir_make_tmp("aic-dvp-XXXXXX", NULL);
    g_autofree char *first = g_build_filename(directory, "source", NULL);
    g_autofree char *second = g_build_filename(directory, "target", NULL);
    QTestState *source = dvp_camera(machine, first, false);
    QTestState *target = dvp_camera(machine, second, true);
    uint32_t next = machine->memory + 0x2000;
    uint8_t stream[32];
    int source_fd = unix_connect(first, NULL);
    int target_fd;
    int64_t source_time;

    g_assert_cmpint(source_fd, >=, 0);
    for (unsigned index = 0; index < sizeof(stream); index++) {
        stream[index] = index;
    }
    setup_dvp(source, machine);
    g_assert_cmpint(send(source_fd, stream, 23, 0), ==, 23);
    dvp_wait_status(source, DVP_LINE);
    dvp_ack_irq(source, machine, DVP_LINE);
    g_assert_cmphex(qtest_readl(source, machine->memory), ==, 0x07050301);
    dvp_destination(source, next, next + 0x1000);
    source_time = qtest_clock_step(source, 1);
    migrate(source, target);
    qtest_clock_set(target, source_time);
    g_assert_cmphex(qtest_readl(target, DVP + 0x158), ==, machine->memory);
    qtest_clock_step(target, 1000000);
    dvp_ack_irq(target, machine, DVP_DONE | DVP_UPDATE);
    g_assert_cmphex(qtest_readl(target, DVP + 0x158), ==, next);
    target_fd = unix_connect(second, NULL);
    g_assert_cmpint(target_fd, >=, 0);
    g_assert_cmpint(send(target_fd, stream + 23, 9, 0), ==, 9);
    dvp_wait_status(target, DVP_LINE);
    dvp_ack_irq(target, machine, DVP_LINE);
    g_assert_cmphex(qtest_readl(target, next), ==, 0x17151311);
    g_assert_cmphex(qtest_readl(target, next + 8), ==, 0x1f1d1b19);
    g_assert_cmphex(qtest_readl(target, next + 0x1000), ==, 0x16141210);
    qtest_clock_step(target, 1000000);
    dvp_ack_irq(target, machine, DVP_DONE);
    g_assert_cmphex(qtest_readl(target, DVP + 0x134), ==, 2);
    close(source_fd);
    close(target_fd);
    qtest_quit(target);
    qtest_quit(source);
    unlink(first);
    unlink(second);
    g_assert_cmpint(rmdir(directory), ==, 0);
}

static void test_dvp_rgb24(gconstpointer opaque)
{
    const DVPMachine *machine = opaque;
    g_autofree char *directory = g_dir_make_tmp("aic-dvp-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(directory, "video", NULL);
    QTestState *qts = qtest_initf(
        "-M %s -bios none -nic none "
        "-chardev socket,id=video,path=%s,server=on,wait=off "
        "-device digital-video-input,chardev=video,sink=/machine/soc/dvp,"
        "encoding=rgb24,width=8,height=2", machine->name, path);
    int fd = unix_connect(path, NULL);
    uint8_t pixels[48];
    uint8_t captured[64];

    g_assert_cmpint(fd, >=, 0);
    for (unsigned index = 0; index < sizeof(pixels); index++) {
        pixels[index] = index + 1;
    }
    setup_dvp(qts, machine);
    qtest_writel(qts, DVP + 0x04, (6 << 8) | 1);
    qtest_writel(qts, DVP + 0x120, 23 << 16);
    qtest_writel(qts, DVP + 0x150, 32);
    dvp_destination(qts, machine->memory, DVP);
    qtest_writel(qts, DVP_ISTA, DVP_UPDATE);
    qtest_memset(qts, machine->memory, 0xff, sizeof(captured));
    g_assert_cmpint(send(fd, pixels, sizeof(pixels), 0), ==, sizeof(pixels));
    dvp_wait_status(qts, DVP_LINE);
    qtest_memread(qts, machine->memory, captured, sizeof(captured));
    for (unsigned row = 0; row < 2; row++) {
        g_assert_cmpmem(captured + row * 32, 24, pixels + row * 24, 24);
        for (unsigned index = 24; index < 32; index++) {
            g_assert_cmphex(captured[row * 32 + index], ==, 0xff);
        }
    }
    g_assert_cmphex(qtest_readl(qts, DVP + 0x148), ==, machine->memory);
    g_assert_cmphex(qtest_readl(qts, DVP + 0x14c), ==, 0);
    dvp_ack_irq(qts, machine, DVP_LINE);
    qtest_clock_step(qts, 1000000);
    dvp_ack_irq(qts, machine, DVP_DONE);
    close(fd);
    qtest_quit(qts);
    unlink(path);
    g_assert_cmpint(rmdir(directory), ==, 0);
}

int main(int argc, char **argv)
{
    static const DVPMachine machines[] = {
        { D12P_MACHINE, 0x30041000, false },
        { D33X_MACHINE, 0x40001000, true },
    };

    g_test_init(&argc, &argv, NULL);
    if (qtest_has_machine(D13X_MACHINE)) {
        qtest_add_func("/d13x/cap", test_d13x_cap);
        qtest_add_func("/d13x/cap-migration", test_d13x_cap_migration);
        qtest_add_func("/d13x/cap-timer", test_d13x_cap_timer);
    }
    if (qtest_has_machine(D12P_MACHINE)) {
        qtest_add_func("/d12p/cap", test_d12p_cap);
        qtest_add_func("/d12p/cap-migration", test_d12p_cap_migration);
    }
    for (unsigned index = 0; index < ARRAY_SIZE(machines); index++) {
        const DVPMachine *machine = &machines[index];
        g_autofree char *capture = g_strdup_printf("/%s/dvp-capture", machine->name);
        g_autofree char *migration = g_strdup_printf("/%s/dvp-migration", machine->name);
        g_autofree char *stream = g_strdup_printf("/%s/dvp-stream-migration", machine->name);

        if (qtest_has_machine(machine->name)) {
            qtest_add_data_func(capture, machine, test_dvp_capture);
            qtest_add_data_func(migration, machine, test_dvp_migration);
            qtest_add_data_func(stream, machine, test_dvp_stream_migration);
            if (machine->port_config) {
                qtest_add_data_func("/d33x/dvp-rgb24", machine, test_dvp_rgb24);
            }
        }
    }
    return g_test_run();
}
