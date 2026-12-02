/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "exec/hwaddr.h"
#include "artinchip-migration.h"

#define MACHINE "-M artinchip-d33x-demo132-nand -bios none"
#define CMU 0x18020000

static void test_ddr_apb(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint64_t controller = 0x18400000;
    const uint64_t phy = 0x18500000;
    const uint32_t apb = BIT(25) | BIT(20);

    g_assert_cmphex(qtest_readl(qts, phy + 0x288), ==, 0);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00210);
    qtest_writel(qts, CMU + 0x210, apb);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, apb);

    qtest_writel(qts, controller + 0x320, 0);
    g_assert_cmphex(qtest_readl(qts, controller + 0x324), ==, 0);
    qtest_writel(qts, controller + 0x324, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x324), ==, 0);
    qtest_writel(qts, controller, 0x1040401);
    qtest_writel(qts, controller + 0x1b0, BIT(5) | BIT(0));
    qtest_writel(qts, controller + 0x320, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x324), ==, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x1bc), ==, 0);
    g_assert_cmphex(qtest_readl(qts, controller), ==, 0x1040401);

    qtest_writel(qts, phy + 0xc0, 0x01234567);
    qtest_writew(qts, phy + 0xc0, 0x89ab);
    g_assert_cmphex(qtest_readl(qts, phy + 0xc0), ==, 0x012389ab);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, BIT(20));
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, apb);
    g_assert_cmphex(qtest_readl(qts, phy + 0xc0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, controller), ==, 0x1040401);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00210);
    qtest_writel(qts, CMU + 0x210, BIT(20));
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00210);
    qtest_writel(qts, CMU + 0x210, apb);
    g_assert_cmphex(qtest_readl(qts, controller), ==, 0);
    g_assert_cmphex(qtest_readl(qts, controller + 0x1b0), ==, 0);
    qtest_quit(qts);
}

static void test_ddr_dfi(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint64_t controller = 0x18400000;
    const uint64_t phy = 0x18500000;
    const uint32_t gate = BIT(25) | BIT(24) | BIT(20) | BIT(16);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00210);
    qtest_writel(qts, CMU + 0x210, gate);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, gate);
    qtest_writel(qts, controller + 0x320, 0);
    qtest_writel(qts, controller + 0x1b0, BIT(5) | BIT(0));
    g_assert_cmphex(qtest_readl(qts, controller + 0x1bc), ==, 0);
    qtest_writel(qts, controller + 0x320, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x1bc), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x15c), ==, 0);

    qtest_writel(qts, CMU + 0xf80, 0x00052700);
    g_assert_cmphex(qtest_readl(qts, controller + 0x1bc), ==, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x04), ==, 0);
    qtest_writel(qts, controller + 0x320, 0);
    qtest_writel(qts, controller + 0x1b0, BIT(0));
    g_assert_cmphex(qtest_readl(qts, controller + 0x04), ==, 0);
    qtest_writel(qts, controller + 0x320, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x04), ==, 1);
    g_assert_cmphex(qtest_readl(qts, phy + 0x15c), ==, 1);

    qtest_writel(qts, controller + 0x320, 0);
    qtest_writel(qts, controller + 0x1b0, 0);
    qtest_writel(qts, controller + 0x320, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x04), ==, 1);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, gate & ~BIT(24));
    g_assert_cmphex(qtest_readl(qts, controller + 0x1bc), ==, 0);
    g_assert_cmphex(qtest_readl(qts, controller + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x15c), ==, 0);
    qtest_quit(qts);
}

static void test_ddr_zq_pending(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const hwaddr phy = 0x18500000;
    const uint32_t apb = BIT(25) | BIT(20);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, apb);
    g_assert_cmphex(qtest_readl(qts, phy + 0x164), ==, 0);

    qtest_writel(qts, phy + 0x98, 0x80db);
    qtest_writel(qts, phy + 0x9c, 0x80aa);
    qtest_writel(qts, phy + 0x94, 0x1ff0fc00);
    qtest_writew(qts, phy + 0x94, 0xfc01);
    g_assert_cmphex(qtest_readl(qts, phy + 0x94), ==, 0x1ff0fc01);
    g_assert_cmphex(qtest_readl(qts, phy + 0x98), ==, 0x80db);
    g_assert_cmphex(qtest_readl(qts, phy + 0x9c), ==, 0x80aa);
    g_assert_cmphex(qtest_readl(qts, phy + 0x164), ==, 0);
    g_assert_cmphex(qtest_readw(qts, phy + 0x166), ==, 0);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, BIT(20));
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, apb);
    g_assert_cmphex(qtest_readl(qts, phy + 0x94), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x164), ==, 0);
    qtest_quit(qts);
}

static void test_ddr_training_registers(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const hwaddr phy = 0x18500000;
    const uint32_t apb = BIT(25) | BIT(20);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, apb);
    qtest_writew(qts, phy + 0xc6, BIT(1));
    g_assert_cmphex(qtest_readl(qts, phy + 0xc4), ==, BIT(17));
    qtest_writel(qts, phy + 0x04, 0x40444690);
    g_assert_cmphex(qtest_readl(qts, phy + 0x174), ==, 0);
    qtest_writel(qts, phy + 0x04, 0x40444609);
    g_assert_cmphex(qtest_readw(qts, phy + 0x174), ==, 0);
    qtest_writel(qts, phy + 0x258, 0x1f000000);
    qtest_writel(qts, phy + 0x358, 0x1f000000);
    g_assert_cmphex(qtest_readl(qts, phy + 0x258), ==, 0x1f000000);
    g_assert_cmphex(qtest_readl(qts, phy + 0x358), ==, 0x1f000000);
    qtest_writel(qts, phy + 0xa4, 0x201);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0);
    qtest_writel(qts, phy + 0xb0, BIT(1));
    g_assert_cmphex(qtest_readl(qts, phy + 0xb0), ==, BIT(1));
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0);
    qtest_writel(qts, phy + 0x22c, 0x141c262c);
    qtest_writel(qts, phy + 0x32c, 0x18202a30);
    qtest_writew(qts, phy + 0x32e, 0x1f24);
    g_assert_cmphex(qtest_readl(qts, phy + 0x22c), ==, 0x141c262c);
    g_assert_cmphex(qtest_readl(qts, phy + 0x32c), ==, 0x1f242a30);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, BIT(20));
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, apb);
    g_assert_cmphex(qtest_readl(qts, phy + 0xc4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x22c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x32c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x358), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0xb0), ==, 0);
    qtest_quit(qts);
}

static void test_ddr_demo132_training_replay(void)
{
    const char *machine = MACHINE " -global artinchip-d33x-ddr."
                          "experimental-demo132-training=on";
    QTestState *qts = qtest_init(machine);
    const hwaddr controller = 0x18400000;
    const hwaddr phy = 0x18500000;
    const uint32_t gate = BIT(25) | BIT(24) | BIT(20) | BIT(16);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00210);
    qtest_writel(qts, CMU + 0x210, gate);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, gate);
    qtest_writel(qts, CMU + 0xf80, 0x00052700);
    qtest_writel(qts, controller + 0x320, 0);
    qtest_writel(qts, controller + 0x1b0, BIT(5) | BIT(0));
    qtest_writel(qts, controller + 0x320, 1);
    qtest_writel(qts, controller + 0x320, 0);
    qtest_writel(qts, controller + 0x1b0, BIT(0));
    qtest_writel(qts, controller + 0x320, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x04), ==, 1);

    qtest_writel(qts, phy + 0x98, 0x80db);
    qtest_writel(qts, phy + 0x94, 0x1ff0fc01);
    g_assert_cmphex(qtest_readl(qts, phy + 0x164), ==, 0);
    qtest_writel(qts, phy + 0x94, 0x1ff0fc00);
    qtest_writel(qts, phy + 0x9c, 0x80aa);
    qtest_writew(qts, phy + 0x94, 0xfc01);
    g_assert_cmphex(qtest_readw(qts, phy + 0x166), ==, 0x1000);
    qtest_writel(qts, phy + 0x94, 0x1ff0fc00);
    g_assert_cmphex(qtest_readl(qts, phy + 0x164), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x160), ==, 0x0f0f0505);

#ifndef _WIN32
    QTestState *target = qtest_initf("%s -incoming defer", machine);

    artinchip_migrate(qts, target);
    qtest_quit(qts);
    qts = target;
    g_assert_cmphex(qtest_readl(qts, phy + 0x160), ==, 0x0f0f0505);
#endif

    qtest_writel(qts, phy + 0x04, 0x40444609);
    g_assert_cmphex(qtest_readl(qts, phy + 0x174), ==, 0);
    qtest_writel(qts, phy + 0x04, 0x40444690);
    g_assert_cmphex(qtest_readl(qts, phy + 0x174), ==, 0x30800);
    qtest_writel(qts, phy + 0x04, 0x40444680);
    g_assert_cmphex(qtest_readl(qts, phy + 0x174), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x380), ==, 0x00210000);
    qtest_writel(qts, phy + 0x04, 0x40444609);
    g_assert_cmphex(qtest_readl(qts, phy + 0x174), ==, 0x403);
    qtest_writel(qts, phy + 0x04, 0x40444608);
    g_assert_cmphex(qtest_readl(qts, phy + 0x384), ==, 0x33445566);
    qtest_writel(qts, phy + 0xa4, 0x201);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 1);
    qtest_writel(qts, phy + 0xa4, 0x200);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0);
    qtest_writel(qts, phy + 0xb0, 0x183);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0);
    qtest_writel(qts, phy + 0xb0, 0x02000183);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0xc0);
    qtest_writel(qts, phy + 0xb0, 0x02000181);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x3e4), ==, 0x1a1a1a);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, BIT(20));
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, gate);
    g_assert_cmphex(qtest_readl(qts, phy + 0x94), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0);
    qtest_writel(qts, phy + 0x04, 0x40444690);
    g_assert_cmphex(qtest_readl(qts, phy + 0x174), ==, 0);
    qtest_quit(qts);
}

#ifndef _WIN32
static void test_replay_mismatch(gconstpointer data)
{
    bool replay = GPOINTER_TO_INT(data);
    const char *options = MACHINE " -global artinchip-d33x-ddr."
                          "experimental-demo132-training=";
    QTestState *source = qtest_initf("%s%s", options, replay ? "on" : "off");
    QTestState *target = qtest_initf("%s%s -incoming defer", options,
                                     replay ? "off" : "on");

    artinchip_migrate_expect_rejection(source, target);
    qtest_quit(target);
    qtest_quit(source);
}
#endif

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/artinchip-d33x/ddr-apb", test_ddr_apb);
    qtest_add_func("/artinchip-d33x/ddr-dfi", test_ddr_dfi);
    qtest_add_func("/artinchip-d33x/ddr-zq-pending", test_ddr_zq_pending);
    qtest_add_func("/artinchip-d33x/ddr-training-registers",
                   test_ddr_training_registers);
    qtest_add_func("/artinchip-d33x/ddr-demo132-training-replay",
                   test_ddr_demo132_training_replay);
#ifndef _WIN32
    qtest_add_data_func("/artinchip-d33x/ddr-migrate-replay-to-default",
                        GINT_TO_POINTER(true), test_replay_mismatch);
    qtest_add_data_func("/artinchip-d33x/ddr-migrate-default-to-replay",
                        GINT_TO_POINTER(false), test_replay_mismatch);
#endif
    return g_test_run();
}
