/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "artinchip-migration.h"

typedef struct I2SMachine {
    const char *name;
    uint32_t gates;
    bool audio_divider;
} I2SMachine;

static void test_i2s_migration(gconstpointer opaque)
{
    const I2SMachine *machine = opaque;
    const uint32_t base = 0x18600000;
    const uint32_t gate = 0x18020820;
    const uint32_t divider = 0x18020230;
    g_autofree char *args = g_strdup_printf("-M %s -bios none", machine->name);
    QTestState *source, *target;

    source = qtest_init(args);
    target = qtest_initf("%s -incoming defer", args);

    if (machine->audio_divider) {
        qtest_writel(source, divider, 1);
    }
    qtest_writel(source, gate, machine->gates);
    qtest_writel(source, base + 0x04, 0x1f77);
    qtest_writel(source, base + 0x24, 0x20);
    qtest_writel(source, base + 0x30, 0x11);
    qtest_writel(source, base + 0x34, 0x110003);
    qtest_writel(source, base + 0x48, 0x76543210);
    qtest_writel(source, base + 0x64, 0x110000);
    qtest_writel(source, base + 0x6c, 0x76543210);
    qtest_writel(source, base + 0x20, 0x12345678);
    qtest_writel(source, base + 0x20, 0x87654321);
    qtest_writel(source, base, 0x6011f);
    g_assert_cmpuint(qtest_readl(source, base + 0x2c), ==, 0);

    artinchip_migrate(source, target);

    if (machine->audio_divider) {
        g_assert_cmphex(qtest_readl(target, divider), ==, 1);
    }
    g_assert_cmphex(qtest_readl(target, gate), ==, machine->gates);
    g_assert_cmpuint(qtest_readl(target, base + 0x2c), ==, 0);
    qtest_clock_step(target, 2000000);
    g_assert_cmpuint(qtest_readl(target, base + 0x2c), ==, 2);
    g_assert_cmphex(qtest_readl(target, base + 0x10), ==, 0x12345678);
    g_assert_cmphex(qtest_readl(target, base + 0x10), ==, 0x87654321);
    qtest_quit(target);
    qtest_quit(source);
}

int main(int argc, char **argv)
{
    static const I2SMachine machines[] = {
        { "artinchip-d12p-d126-demo124-nor", 0x1130000 },
        { "artinchip-d13x-d133cbv-nor", 0x3100, true },
    };

    g_test_init(&argc, &argv, NULL);
    for (unsigned index = 0; index < ARRAY_SIZE(machines); index++) {
        const I2SMachine *machine = &machines[index];
        g_autofree char *name = g_strdup_printf("/%s/i2s-migration",
                                                machine->name);

        if (qtest_has_machine(machine->name)) {
            qtest_add_data_func(name, machine, test_i2s_migration);
        }
    }
    return g_test_run();
}
