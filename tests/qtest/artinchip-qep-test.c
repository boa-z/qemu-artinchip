/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define PWMCS_CMU 0x18020814
#define D12P_PWMCS 0x11040000
#define D13X_PWMCS 0x18200000
#define D21X_PWMCS 0x18200000
#define D33X_PWMCS 0x11200000
#define QEP_GLOBAL_IRQ 0xf010
#define QEP_GLOBAL_CLOCK 0xf028
#define QEP_GLOBAL_RESET 0xf038
#define QEP_CHANNEL(index) (0x2000 + 0x100 * (index))
#define QEP_START 0x04
#define QEP_END 0x08
#define QEP_COMPARE 0x0c
#define QEP_INDEX_CAPTURE 0x10
#define QEP_DECODER 0x2c
#define QEP_CTRL 0x30
#define QEP_CAPTURE_CTRL 0x34
#define QEP_COMPARE_CTRL 0x38
#define QEP_IRQ_ENABLE 0x3c
#define QEP_IRQ_FLAGS 0x40
#define QEP_IRQ_CLEAR 0x44
#define QEP_STATUS 0x4c
#define QEP_CAPTURE_TIMER 0x50
#define QEP_CAPTURE_DELTA 0x54
#define QEP_CAPTURE_DELTA_LATCH 0x5c
#define QEP_INPUT_CTRL 0x68
#define QEP_INPUT_SOURCE 0x8c
#define CLIC_PENDING(irq) (0x20801000 + 4 * (irq))

static void encoder(QTestState *qts, unsigned channel, unsigned signal,
                    int level)
{
    qtest_set_irq_in(qts, "/machine/soc/qep", "encoder-in",
                     4 * channel + signal, level);
}

static void setup_qep(QTestState *qts, uint32_t base)
{
    qtest_writel(qts, base + QEP_END, 15);
    qtest_writel(qts, base + QEP_COMPARE, 4);
    qtest_writel(qts, base + QEP_COMPARE_CTRL, BIT(12));
    qtest_writel(qts, base + QEP_IRQ_ENABLE, BIT(8) | BIT(10));
    qtest_writel(qts, base + QEP_INPUT_CTRL, 3);
    qtest_writel(qts, base + QEP_CTRL, BIT(12) | BIT(4) | BIT(3));
}

static void rotate_forward(QTestState *qts, unsigned channel)
{
    encoder(qts, channel, 0, 1);
    encoder(qts, channel, 1, 1);
    encoder(qts, channel, 0, 0);
    encoder(qts, channel, 1, 0);
}

static void enable_d13x(QTestState *qts)
{
    qtest_writel(qts, 0x18020004, 0x80151800);
    qtest_writel(qts, 0x18020240, 5);
    qtest_writel(qts, PWMCS_CMU, 0x3100);
}

static void test_d13x_qep(void)
{
    const uint32_t base = D13X_PWMCS + QEP_CHANNEL(2);
    QTestState *qts = qtest_init("-M artinchip-d13x-d133cbv-nor -bios none");

    enable_d13x(qts);
    qtest_writel(qts, D13X_PWMCS + QEP_GLOBAL_CLOCK, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, D13X_PWMCS + QEP_GLOBAL_CLOCK), ==, 0x3ff);
    setup_qep(qts, base);
    qtest_writel(qts, 0x18700488, 6);
    qtest_writel(qts, 0x1870048c, 6);
    qtest_set_irq_in(qts, "/machine/soc/gpio", "pin-in", 130, 1);
    qtest_set_irq_in(qts, "/machine/soc/gpio", "pin-in", 131, 1);
    qtest_set_irq_in(qts, "/machine/soc/gpio", "pin-in", 130, 0);
    qtest_set_irq_in(qts, "/machine/soc/gpio", "pin-in", 131, 0);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 4);
    g_assert_cmphex(qtest_readl(qts, D13X_PWMCS + QEP_GLOBAL_IRQ), ==, BIT(2));
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(27)), ==, 1);
    encoder(qts, 2, 2, 1);
    g_assert_cmpuint(qtest_readl(qts, base + QEP_INDEX_CAPTURE), ==, 4);
    qtest_writel(qts, base + QEP_IRQ_CLEAR, BIT(8));
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(27)), ==, 1);
    qtest_writel(qts, base + QEP_IRQ_CLEAR, BIT(10));
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(27)), ==, 0);
    qtest_set_irq_in(qts, "/machine/soc/gpio", "pin-in", 131, 1);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 3);
    g_assert_cmphex(qtest_readl(qts, base + QEP_STATUS) & BIT(5), ==, 0);
    qtest_writel(qts, PWMCS_CMU, 0x3000);
    qtest_set_irq_in(qts, "/machine/soc/gpio", "pin-in", 130, 1);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 3);
    qtest_writel(qts, PWMCS_CMU, 0x3100);
    qtest_set_irq_in(qts, "/machine/soc/gpio", "pin-in", 131, 0);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 2);
    qtest_writel(qts, PWMCS_CMU, 0x1100);
    qtest_writel(qts, PWMCS_CMU, 0x3100);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, D13X_PWMCS + QEP_GLOBAL_CLOCK), ==, 0);
    qtest_quit(qts);
}

static void test_d13x_capture_clock(void)
{
    const uint32_t base = D13X_PWMCS + QEP_CHANNEL(0);
    const uint32_t gate = D13X_PWMCS + QEP_GLOBAL_CLOCK;
    QTestState *qts = qtest_init("-M artinchip-d13x-d133cbv-nor -bios none");

    enable_d13x(qts);
    qtest_writel(qts, gate, BIT(0));
    qtest_writel(qts, base + QEP_CAPTURE_CTRL, BIT(15) | (2 << 4));
    for (unsigned tick = 0; tick < 8; tick++) {
        qtest_clock_step(qts, 10);
        qtest_writel(qts, gate, BIT(0) | ((tick & 1) << 1));
        qtest_writel(qts, base + QEP_CAPTURE_CTRL, BIT(15) | (2 << 4));
    }
    g_assert_cmpuint(qtest_readl(qts, base + QEP_CAPTURE_TIMER), ==, 2);
    qtest_writel(qts, gate, 0);
    qtest_clock_step(qts, 160);
    g_assert_cmpuint(qtest_readl(qts, base + QEP_CAPTURE_TIMER), ==, 2);
    qtest_writel(qts, gate, BIT(0));
    qtest_clock_step(qts, 40);
    g_assert_cmpuint(qtest_readl(qts, base + QEP_CAPTURE_TIMER), ==, 3);
    qtest_quit(qts);
}

static void qep_migrate(QTestState *source, QTestState *target)
{
    g_autofree char *dir = g_dir_make_tmp("artinchip-qep-XXXXXX", NULL);
    g_autofree char *path = NULL;
    g_autofree char *uri = NULL;
    bool complete = false;

    g_assert_nonnull(dir);
    path = g_build_filename(dir, "migration", NULL);
    uri = g_strdup_printf("unix:%s", path);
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
    g_assert_cmpint(rmdir(dir), ==, 0);
}

static void test_d13x_qep_migration(void)
{
    const uint32_t base = D13X_PWMCS + QEP_CHANNEL(9);
    QTestState *source = qtest_init("-M artinchip-d13x-d133cbv-nor -bios none");
    QTestState *target = qtest_init("-M artinchip-d13x-d133cbv-nor "
                                    "-bios none -incoming defer");
    int64_t source_time;

    enable_d13x(source);
    qtest_writel(source, D13X_PWMCS + QEP_GLOBAL_CLOCK, BIT(9));
    setup_qep(source, base);
    qtest_writel(source, base + QEP_COMPARE, 1);
    qtest_writel(source, base + QEP_CAPTURE_CTRL, BIT(15) | 1);
    source_time = qtest_clock_step(source, 100);
    encoder(source, 9, 0, 1);
    g_assert_cmpuint(qtest_readb(source, CLIC_PENDING(27)), ==, 1);
    qep_migrate(source, target);
    g_assert_cmpuint(qtest_readl(target, base), ==, 1);
    g_assert_cmpuint(qtest_readb(target, CLIC_PENDING(27)), ==, 1);
    qtest_clock_set(target, source_time + 150);
    encoder(target, 9, 1, 1);
    g_assert_cmpuint(qtest_readl(target, base), ==, 2);
    g_assert_cmpuint(qtest_readl(target, base + QEP_CAPTURE_DELTA) & 0xffff,
                     ==, 25);
    g_assert_cmpuint(qtest_readl(target, base + QEP_CAPTURE_DELTA_LATCH) &
                     0xffff, ==, 25);
    qtest_writel(target, base + QEP_IRQ_CLEAR, BIT(8));
    g_assert_cmpuint(qtest_readb(target, CLIC_PENDING(27)), ==, 0);
    qtest_quit(source);
    qtest_quit(target);
}

static void test_d12p_qep(void)
{
    const uint32_t base0 = D12P_PWMCS + QEP_CHANNEL(0);
    const uint32_t base1 = D12P_PWMCS + QEP_CHANNEL(1);
    QTestState *qts = qtest_init("-M artinchip-d12p-d126-demo124-nor "
                                "-bios none");

    qtest_writel(qts, PWMCS_CMU, BIT(24) | BIT(21));
    qtest_writel(qts, D12P_PWMCS + QEP_GLOBAL_CLOCK, 3);
    setup_qep(qts, base0);
    setup_qep(qts, base1);
    rotate_forward(qts, 0);
    g_assert_cmpuint(qtest_readl(qts, base0), ==, 4);
    g_assert_cmpuint(qtest_readl(qts, base1), ==, 0);
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(119)), ==, 1);
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(120)), ==, 0);
    rotate_forward(qts, 1);
    qtest_writel(qts, base0 + QEP_IRQ_CLEAR, BIT(8));
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(119)), ==, 0);
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(120)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, D12P_PWMCS + QEP_GLOBAL_IRQ), ==, BIT(1));
    qtest_quit(qts);
}

static void test_d21x_qep(void)
{
    const uint32_t base = D21X_PWMCS + QEP_CHANNEL(0);
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-bios none -nic none");

    qtest_writel(qts, 0x18020004, 0x80151800);
    qtest_writel(qts, PWMCS_CMU, 0x3105);
    setup_qep(qts, base);
    rotate_forward(qts, 0);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 0);
    qtest_writel(qts, D21X_PWMCS + 0xf000, BIT(24));
    rotate_forward(qts, 0);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 4);
    g_assert_cmphex(qtest_readl(qts, D21X_PWMCS + QEP_GLOBAL_IRQ), ==, BIT(0));
    g_assert_cmphex(qtest_readl(qts, 0x20001000) & BIT(27), ==, BIT(27));
    qtest_writel(qts, 0x20000000 + 4 * 27, 1);
    qtest_writel(qts, 0x20002000, BIT(27));
    g_assert_cmpuint(qtest_readl(qts, 0x20200004), ==, 27);
    qtest_writel(qts, base + QEP_IRQ_CLEAR, BIT(8));
    qtest_writel(qts, 0x20200004, 27);
    g_assert_cmphex(qtest_readl(qts, 0x20001000) & BIT(27), ==, 0);
    qtest_writel(qts, base + QEP_CTRL, 0);
    qtest_writel(qts, base + QEP_COMPARE, 2);
    qtest_writel(qts, base + QEP_DECODER, (2 << 14) | BIT(8));
    qtest_writel(qts, base + QEP_CTRL, BIT(3));
    encoder(qts, 0, 0, 1);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 0);
    encoder(qts, 0, 0, 0);
    encoder(qts, 0, 0, 1);
    encoder(qts, 0, 0, 0);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 2);
    g_assert_cmphex(qtest_readl(qts, 0x20001000) & BIT(27), ==, BIT(27));
    qtest_quit(qts);
}

static void test_d33x_qep(void)
{
    const uint32_t base = D33X_PWMCS + QEP_CHANNEL(9);
    QTestState *qts = qtest_init("-M artinchip-d33x-demo -bios none -nic none");

    qtest_writel(qts, PWMCS_CMU, BIT(24) | BIT(21));
    qtest_writel(qts, D33X_PWMCS + QEP_GLOBAL_CLOCK, BIT(9));
    setup_qep(qts, base);
    qtest_writel(qts, base + QEP_START, 15);
    qtest_writel(qts, base + QEP_CTRL, BIT(12) | BIT(7) | BIT(3));
    qtest_writel(qts, base + QEP_IRQ_ENABLE, BIT(6));
    g_assert_cmpuint(qtest_readl(qts, base), ==, 15);
    encoder(qts, 9, 0, 1);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 0);
    encoder(qts, 9, 0, 0);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 15);
    g_assert_cmphex(qtest_readl(qts, base + QEP_IRQ_FLAGS) & 0x60, ==, 0x60);
    g_assert_cmphex(qtest_readl(qts, 0x20001004) & BIT(53 % 32),
                    ==, BIT(53 % 32));
    qtest_writel(qts, 0x20000000 + 4 * 53, 1);
    qtest_writel(qts, 0x20002004, BIT(53 % 32));
    g_assert_cmpuint(qtest_readl(qts, 0x20200004), ==, 53);
    qtest_writel(qts, D33X_PWMCS + QEP_GLOBAL_RESET, 0x1ff);
    qtest_writel(qts, 0x20200004, 53);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + QEP_IRQ_FLAGS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x20001004) & BIT(53 % 32), ==, 0);
    qtest_writel(qts, D33X_PWMCS + QEP_GLOBAL_RESET, 0x3ff);
    qtest_writel(qts, base + QEP_END, 3);
    qtest_writel(qts, base + QEP_INPUT_CTRL, 1);
    qtest_writel(qts, base + QEP_CTRL, (3 << 4) | BIT(3));
    encoder(qts, 9, 0, 1);
    encoder(qts, 9, 1, 1);
    encoder(qts, 9, 2, 1);
    encoder(qts, 9, 0, 0);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 3);
    encoder(qts, 9, 1, 0);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, base + QEP_INDEX_CAPTURE), ==, 3);
    g_assert_cmphex(qtest_readl(qts, base + QEP_IRQ_FLAGS) & BIT(10),
                    ==, BIT(10));
    encoder(qts, 9, 1, 1);
    g_assert_cmpuint(qtest_readl(qts, base), ==, 3);
    g_assert_cmpuint(qtest_readl(qts, base + QEP_INDEX_CAPTURE), ==, 0);
    qtest_quit(qts);
}

static void test_d33x_qep_epwm(void)
{
    const uint32_t qep = D33X_PWMCS + QEP_CHANNEL(9);
    const uint32_t epwm = D33X_PWMCS + 5 * 0x100;
    QTestState *qts = qtest_init("-M artinchip-d33x-demo -bios none -nic none");
    QTestState *target;

    qtest_writel(qts, PWMCS_CMU, BIT(24) | BIT(21));
    qtest_writel(qts, D33X_PWMCS + 0xf020, BIT(5));
    qtest_writel(qts, D33X_PWMCS + 0xf014, 1);
    qtest_writel(qts, epwm + 0x28, 3 << 6);
    qtest_writel(qts, D33X_PWMCS + QEP_GLOBAL_CLOCK, BIT(9));
    setup_qep(qts, qep);
    qtest_writel(qts, qep + QEP_INPUT_SOURCE, 0x160606);
    rotate_forward(qts, 9);
    g_assert_cmpuint(qtest_readl(qts, qep), ==, 0);
    qtest_writel(qts, epwm + 0x2c, 2 | (1 << 2));
    qtest_writel(qts, epwm + 0x2c, 2 | (2 << 2));
    g_assert_cmpuint(qtest_readl(qts, qep + QEP_INDEX_CAPTURE), ==, 1);
    target = qtest_init("-M artinchip-d33x-demo -bios none -nic none "
                        "-incoming defer");
    qep_migrate(qts, target);
    qtest_quit(qts);
    qts = target;
    g_assert_cmpuint(qtest_readl(qts, qep), ==, 2);
    g_assert_cmphex(qtest_readl(qts, qep + QEP_INPUT_SOURCE), ==, 0x160606);
    qtest_writel(qts, epwm + 0x2c, 1 | (2 << 2));
    qtest_writel(qts, epwm + 0x2c, 1 | (1 << 2));
    g_assert_cmpuint(qtest_readl(qts, qep), ==, 4);
    g_assert_cmphex(qtest_readl(qts, qep + QEP_IRQ_FLAGS) & (BIT(8) | BIT(10)),
                    ==, BIT(8) | BIT(10));
    qtest_writel(qts, D33X_PWMCS + QEP_GLOBAL_RESET, 0x1ff);
    g_assert_cmphex(qtest_readl(qts, qep + QEP_INPUT_SOURCE), ==, 0);
    qtest_writel(qts, D33X_PWMCS + QEP_GLOBAL_RESET, 0x3ff);
    setup_qep(qts, qep);
    rotate_forward(qts, 9);
    g_assert_cmpuint(qtest_readl(qts, qep), ==, 4);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (!strcmp(qtest_get_arch(), "riscv32")) {
        if (qtest_has_machine("artinchip-d13x-d133cbv-nor")) {
            qtest_add_func("artinchip-d13x/qep-gpio", test_d13x_qep);
            qtest_add_func("artinchip-d13x/qep-capture-clock",
                           test_d13x_capture_clock);
            qtest_add_func("artinchip-d13x/qep-migration",
                            test_d13x_qep_migration);
        }
        if (qtest_has_machine("artinchip-d12p-d126-demo124-nor")) {
            qtest_add_func("artinchip-d126/qep-clic", test_d12p_qep);
        }
    } else {
        if (qtest_has_machine("artinchip-d21x-d213ecv-demo")) {
            qtest_add_func("artinchip-d213/qep-shared-clock", test_d21x_qep);
        }
        if (qtest_has_machine("artinchip-d33x-demo")) {
            qtest_add_func("artinchip-d33x/qep-wrap-reset", test_d33x_qep);
            qtest_add_func("artinchip-d33x/qep-epwm-input", test_d33x_qep_epwm);
        }
    }
    return g_test_run();
}
