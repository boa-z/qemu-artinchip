/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define D13X_MACHINE "artinchip-d13x-d133cbv-nor"
#define D12P_MACHINE "artinchip-d12p-d126-demo124-nor"
#define D33X_MACHINE "artinchip-d33x-demo132-nand"
#define D13X_EPWM 0x18200000
#define D12P_EPWM 0x11040000
#define D13X_GPIO_PD_PIN_CFG 0x18700380
#define GPIO_PD0 (3 * 32)
#define GPIO_PD1 (GPIO_PD0 + 1)
#define PWMCS_CMU 0x18020814
#define D13X_GATES 0x3100
#define D12P_GATES (BIT(24) | BIT(21))
#define EPWM_CHANNEL(base, channel) ((base) + 0x100 * (channel))
#define EPWM_GLOBAL(base, offset) ((base) + 0xf000 + (offset))
#define CLIC_PENDING(irq) (0x20801000 + 4 * (irq))

static void d13x_clock(QTestState *qts)
{
    qtest_writel(qts, 0x18020004, 0x80151800);
    qtest_writel(qts, 0x18020240, 5);
    qtest_writel(qts, PWMCS_CMU, D13X_GATES);
}

static void d12p_clock(QTestState *qts)
{
    qtest_writel(qts, PWMCS_CMU, D12P_GATES);
    qtest_writel(qts, 0x18020fe8, 0xa1c00000);
    qtest_writel(qts, 0x18020000, BIT(20) | BIT(16) | (24 << 8));
    qtest_writel(qts, 0x18020fe8, 0xa1c00180);
    qtest_writel(qts, 0x18020180, BIT(12) | 2);
}

static void configure_pwm(QTestState *qts, uint64_t channel, unsigned compare)
{
    qtest_writel(qts, channel + 0x00, 9);
    qtest_writel(qts, channel + 0x14, compare);
    qtest_writel(qts, channel + 0x20, 2 | BIT(4));
    qtest_writel(qts, channel + 0x0c, 0);
}

static void test_d13x_epwm(void)
{
    QTestState *qts = qtest_init("-M " D13X_MACHINE " -bios none");
    uint64_t channel = EPWM_CHANNEL(D13X_EPWM, 11);
    const uint32_t cap = 0x18201000;

    qtest_irq_intercept_out_named(qts, "/machine/soc/gpio", "pin-out");
    qtest_writel(qts, D13X_GPIO_PD_PIN_CFG, 7);
    qtest_writel(qts, D13X_GPIO_PD_PIN_CFG + 4, 7);
    d13x_clock(qts);
    qtest_writel(qts, EPWM_GLOBAL(D13X_EPWM, 0x20), UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL(D13X_EPWM, 0x20)), ==, 0xfff);
    g_assert_cmphex(qtest_readl(qts, channel + 0xfc), ==, 0x200);

    configure_pwm(qts, channel, 4);
    qtest_writel(qts, channel + 0x30, 0xb);
    qtest_writel(qts, channel + 0x34, 2);
    qtest_writel(qts, channel + 0x38, 3);
    qtest_writel(qts, channel + 0x58, BIT(3) | 2);
    qtest_writel(qts, channel + 0x5c, 1);
    qtest_writel(qts, EPWM_GLOBAL(D13X_EPWM, 0x24), 1);
    qtest_writel(qts, cap + 0x34, 0xc);
    qtest_writel(qts, cap + 0x18, BIT(8) | 1);
    qtest_writel(qts, cap + 0x1c, BIT(4) | 1);
    qtest_writel(qts, EPWM_GLOBAL(D13X_EPWM, 0x14), 1);
    qtest_clock_step(qts, 19);
    g_assert_false(qtest_get_irq(qts, GPIO_PD1));
    g_assert_false(qtest_get_irq(qts, GPIO_PD0));
    qtest_clock_step(qts, 1);
    g_assert_true(qtest_get_irq(qts, GPIO_PD1));

    qtest_writel(qts, channel + 0x1c, 1);
    qtest_writel(qts, channel + 0x14, 5);
    qtest_clock_step(qts, 20);
    g_assert_false(qtest_get_irq(qts, GPIO_PD1));
    g_assert_cmpuint(qtest_readl(qts, cap + 8), ==, 4);
    g_assert_false(qtest_get_irq(qts, GPIO_PD0));
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(25)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL(D13X_EPWM, 0x04)), ==, BIT(11));
    qtest_writel(qts, channel + 0x64, BIT(0));
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(25)), ==, 0);
    qtest_clock_step(qts, 29);
    g_assert_false(qtest_get_irq(qts, GPIO_PD0));
    qtest_clock_step(qts, 1);
    g_assert_true(qtest_get_irq(qts, GPIO_PD0));
    g_assert_cmphex(qtest_readl(qts, channel + 0x1c), ==, BIT(8) | 1);
    qtest_clock_step(qts, 20);
    g_assert_cmphex(qtest_readl(qts, channel + 0x1c), ==, 1);

    qtest_writel(qts, channel + 0x1c, 5);
    qtest_writel(qts, channel + 0x14, 8);
    qtest_writel(qts, channel + 0x04, 6);
    qtest_writel(qts, channel + 0x0c, BIT(6) | BIT(2));
    g_assert_cmpuint(qtest_readl(qts, channel + 0x08), ==, 6);
    g_assert_cmphex(qtest_readl(qts, channel + 0x1c), ==, 5);
    qtest_writel(qts, PWMCS_CMU, D13X_GATES & ~BIT(8));
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, channel + 0x08), ==, 6);
    qtest_writel(qts, PWMCS_CMU, D13X_GATES);
    qtest_clock_step(qts, 20);
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(25)), ==, 1);
    qtest_writel(qts, PWMCS_CMU, D13X_GATES & ~BIT(13));
    qtest_writel(qts, PWMCS_CMU, D13X_GATES);
    g_assert_cmpuint(qtest_readl(qts, channel + 0x14), ==, 0);
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(25)), ==, 0);
    qtest_quit(qts);
}

static void test_d13x_epwm_fault(void)
{
    const char *gpio = "/machine/soc/gpio";
    const unsigned fault_pad = 2 * 32 + 8;
    QTestState *qts = qtest_init("-M " D13X_MACHINE " -bios none");
    uint64_t channel = EPWM_CHANNEL(D13X_EPWM, 11);

    qtest_irq_intercept_out_named(qts, "/machine/soc/epwm", "pwm");
    d13x_clock(qts);
    qtest_writel(qts, 0x187002a0, 6);
    configure_pwm(qts, channel, 4);
    qtest_writel(qts, channel + 0x44, 2 | BIT(2));
    qtest_writel(qts, channel + 0x48, BIT(1) | BIT(2));
    qtest_writel(qts, channel + 0x40, BIT(16) | BIT(8));
    qtest_writel(qts, EPWM_GLOBAL(D13X_EPWM, 0x20), BIT(11));
    qtest_writel(qts, EPWM_GLOBAL(D13X_EPWM, 0x14), 1);
    g_assert_true(qtest_get_irq(qts, 22));
    qtest_set_irq_in(qts, gpio, "pin-in", fault_pad, 1);
    g_assert_false(qtest_get_irq(qts, 22));
    g_assert_true(qtest_get_irq(qts, 23));
    g_assert_cmphex(qtest_readl(qts, channel + 0x4c), ==, 3);
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(24)), ==, 1);
    qtest_set_irq_in(qts, gpio, "pin-in", fault_pad, 0);
    qtest_clock_step(qts, 99);
    g_assert_true(qtest_get_irq(qts, 23));
    qtest_clock_step(qts, 1);
    g_assert_true(qtest_get_irq(qts, 22));
    g_assert_false(qtest_get_irq(qts, 23));
    qtest_writel(qts, channel + 0x50, 3);
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(24)), ==, 0);

    qtest_writel(qts, channel + 0x40, BIT(16) | BIT(0));
    qtest_set_irq_in(qts, gpio, "pin-in", fault_pad, 1);
    qtest_set_irq_in(qts, gpio, "pin-in", fault_pad, 0);
    qtest_clock_step(qts, 100);
    g_assert_cmphex(qtest_readl(qts, channel + 0x4c), ==, 5);
    g_assert_false(qtest_get_irq(qts, 22));
    g_assert_true(qtest_get_irq(qts, 23));
    qtest_writel(qts, channel + 0x50, 5);
    g_assert_true(qtest_get_irq(qts, 22));
    g_assert_false(qtest_get_irq(qts, 23));
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(24)), ==, 0);
    qtest_quit(qts);
}

static void test_d13x_epwm_migration(void)
{
    const uint64_t channel = EPWM_CHANNEL(D13X_EPWM, 11);
    g_autofree char *directory = g_dir_make_tmp("artinchip-epwm-XXXXXX", NULL);
    g_autofree char *socket_path = NULL;
    g_autofree char *uri = NULL;
    const char *args = "-M " D13X_MACHINE " -bios none";
    QTestState *source;
    QTestState *target;
    bool complete = false;

    g_assert_nonnull(directory);
    socket_path = g_build_filename(directory, "migration", NULL);
    uri = g_strdup_printf("unix:%s", socket_path);
    source = qtest_init(args);
    target = qtest_initf("%s -incoming defer", args);
    qtest_irq_intercept_out_named(source, "/machine/soc/gpio", "pin-out");
    qtest_irq_intercept_out_named(target, "/machine/soc/gpio", "pin-out");

    qtest_writel(source, D13X_GPIO_PD_PIN_CFG, 7);
    qtest_writel(source, D13X_GPIO_PD_PIN_CFG + 4, 7);
    d13x_clock(source);
    configure_pwm(source, channel, 4);
    qtest_writel(source, channel + 0x30, 0xb);
    qtest_writel(source, channel + 0x34, 2);
    qtest_writel(source, channel + 0x38, 3);
    qtest_writel(source, EPWM_GLOBAL(D13X_EPWM, 0x20), BIT(11));
    qtest_writel(source, EPWM_GLOBAL(D13X_EPWM, 0x14), 1);
    qtest_clock_step(source, 15);
    qtest_clock_set(target, 15);
    g_assert_false(qtest_get_irq(source, GPIO_PD0));
    g_assert_false(qtest_get_irq(source, GPIO_PD1));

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

    g_assert_cmphex(qtest_readl(target, D13X_GPIO_PD_PIN_CFG), ==, 7);
    g_assert_cmphex(qtest_readl(target, D13X_GPIO_PD_PIN_CFG + 4), ==, 7);
    g_assert_false(qtest_get_irq(target, GPIO_PD0));
    g_assert_false(qtest_get_irq(target, GPIO_PD1));
    qtest_clock_step(target, 4);
    g_assert_false(qtest_get_irq(target, GPIO_PD1));
    qtest_clock_step(target, 1);
    g_assert_true(qtest_get_irq(target, GPIO_PD1));
    qtest_clock_step(target, 20);
    g_assert_false(qtest_get_irq(target, GPIO_PD1));
    g_assert_false(qtest_get_irq(target, GPIO_PD0));
    qtest_clock_step(target, 29);
    g_assert_false(qtest_get_irq(target, GPIO_PD0));
    qtest_clock_step(target, 1);
    g_assert_true(qtest_get_irq(target, GPIO_PD0));
    qtest_quit(target);
    qtest_quit(source);
    unlink(socket_path);
    g_assert_cmpint(rmdir(directory), ==, 0);
}

static void test_d12p_epwm(void)
{
    QTestState *qts = qtest_init("-M " D12P_MACHINE " -bios none");

    qtest_irq_intercept_out_named(qts, "/machine/soc/epwm", "pwm");
    d12p_clock(qts);
    qtest_writel(qts, EPWM_GLOBAL(D12P_EPWM, 0x20), UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL(D12P_EPWM, 0x20)), ==, 7);
    for (unsigned index = 0; index < 3; index++) {
        uint64_t channel = EPWM_CHANNEL(D12P_EPWM, index);

        configure_pwm(qts, channel, 2 + index);
        qtest_writel(qts, channel + 0x58, BIT(4) | 2);
        qtest_writel(qts, channel + 0x5c, 1);
    }
    qtest_writel(qts, EPWM_GLOBAL(D12P_EPWM, 0x14), 1);
    qtest_clock_step(qts, 10);
    for (unsigned index = 0; index < 3; index++) {
        g_assert_true(qtest_get_irq(qts, 2 * index));
        g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(108 + index)), ==, 0);
    }
    for (unsigned index = 0; index < 3; index++) {
        qtest_clock_step(qts, 10);
        g_assert_false(qtest_get_irq(qts, 2 * index));
        g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(108 + index)), ==, 1);
        if (index < 2) {
            g_assert_true(qtest_get_irq(qts, 2 * (index + 1)));
            g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(109 + index)), ==, 0);
        }
    }
    qtest_writel(qts, EPWM_CHANNEL(D12P_EPWM, 1) + 0x64, 1);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL(D12P_EPWM, 0x04)), ==, 5);
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(109)), ==, 0);
    qtest_writel(qts, PWMCS_CMU, D12P_GATES & ~BIT(24));
    qtest_writel(qts, PWMCS_CMU, D12P_GATES);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL(D12P_EPWM, 0x04)), ==, 0);
    qtest_quit(qts);
}

static void test_d33x_epwm_fault(void)
{
    const uint32_t channel = 0x11200000;
    QTestState *qts = qtest_init("-M " D33X_MACHINE " -bios none");

    qtest_irq_intercept_out_named(qts, "/machine/soc/epwm", "pwm");
    qtest_writel(qts, PWMCS_CMU, D12P_GATES);
    configure_pwm(qts, channel, 4);
    qtest_writel(qts, channel + 0x44, 2 | BIT(2));
    qtest_writel(qts, channel + 0x48, BIT(2));
    qtest_writel(qts, EPWM_GLOBAL(channel, 0x20), 1);
    qtest_writel(qts, EPWM_GLOBAL(channel, 0x14), 1);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_writel(qts, channel + 0x54, BIT(2));
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_true(qtest_get_irq(qts, 1));
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL(channel, 8)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, 0x20001004) & BIT(50 % 32),
                    ==, BIT(50 % 32));
    qtest_writel(qts, channel + 0x50, BIT(2) | BIT(0));
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_false(qtest_get_irq(qts, 1));
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL(channel, 8)), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_machine(D13X_MACHINE)) {
        qtest_add_func("/artinchip/epwm/d13x-waveform", test_d13x_epwm);
        qtest_add_func("/artinchip/epwm/d13x-fault", test_d13x_epwm_fault);
        qtest_add_func("/artinchip/epwm/d13x-migration", test_d13x_epwm_migration);
    }
    if (qtest_has_machine(D12P_MACHINE)) {
        qtest_add_func("/artinchip/epwm/d12p-waveform", test_d12p_epwm);
    }
    if (qtest_has_machine(D33X_MACHINE)) {
        qtest_add_func("/artinchip/epwm/d33x-fault", test_d33x_epwm_fault);
    }
    return g_test_run();
}
