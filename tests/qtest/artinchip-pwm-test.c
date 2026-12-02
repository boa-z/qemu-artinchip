/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define PWM_CMU        0x18020990
#define PWM_GATES      (BIT(8) | BIT(12) | BIT(13) | 23)
#define PWM            0x19240000
#define PWM_CH(index)  (PWM + 0x300 + (index) * 0x100)
#define PWM_COUNT      0x10
#define PWM_PERIOD     0x14
#define PWM_COMPARE    0x20
#define PWM_ACTION_A   0x28
#define PWM_ACTION_B   0x2c
#define PWM_IRQ_SEL    0x44
#define PWM_IRQ_PENDING 0x4c

#define D33X_MACHINE "artinchip-d33x-demo132-nand"
#define D126_MACHINE "artinchip-d12p-d126-demo124-nor"
#define D213_MACHINE "artinchip-d21x-d213ecv-demo"
#define D133_MACHINE "artinchip-d13x-d133cbv-nor"

#define XPWM_ENABLE     BIT(0)
#define XPWM_FIFO_DMA   (BIT(1) | BIT(4) | BIT(6))
#define XPWM_FIFO_AVAIL BIT(3)
#define XPWM_FIFO       0x20
#define XPWM_FIFO_COUNT 0x10
#define XPWM_PULSES     0x24
#define XPWM_CMU_GATES  (BIT(21) | BIT(24))

static QTestState *pwm_start(const char *options)
{
    bool rv32 = !strcmp(qtest_get_arch(), "riscv32");
    const char *machine = rv32 ? D133_MACHINE : D213_MACHINE;

    return qtest_initf("-M %s -bios none -nic none %s", machine, options);
}

static void pwm_setup(QTestState *qts)
{
    qtest_irq_intercept_out_named(qts, "/machine/soc/pwm", "pwm");
    qtest_writel(qts, 0x18020004, 0);
    qtest_writel(qts, PWM_CMU, PWM_GATES);
    qtest_writel(qts, PWM_CH(3) + PWM_PERIOD, 9);
    qtest_writel(qts, PWM_CH(3) + 0x18, 0xa);
    qtest_writel(qts, PWM_CH(3) + PWM_COMPARE, 3);
    qtest_writel(qts, PWM_CH(3) + PWM_ACTION_A, 2 | (1 << 4));
    qtest_writel(qts, PWM_CH(3) + PWM_ACTION_B, 1 | (2 << 4));
    qtest_writel(qts, PWM_CH(3) + PWM_IRQ_SEL, BIT(3) | 4);
    qtest_writel(qts, PWM + 0xc, BIT(3));
    qtest_writel(qts, PWM + 8, BIT(3));
    qtest_writel(qts, PWM + 4, BIT(3));
    qtest_writel(qts, PWM, 1);
}

static unsigned pwm_cpu_pending(QTestState *qts)
{
    if (!strcmp(qtest_get_arch(), "riscv32")) {
        return qtest_readb(qts, 0x20801000 + 4 * 90) & BIT(0);
    }
    return !!(qtest_readl(qts, 0x20001008) & BIT(90 % 32));
}

static void pwm_waveform(void)
{
    bool plic = !strcmp(qtest_get_arch(), "riscv64");
    QTestState *qts = pwm_start("");

    pwm_setup(qts);
    g_assert_true(qtest_get_irq(qts, 6));
    g_assert_false(qtest_get_irq(qts, 7));
    qtest_clock_step(qts, 2001);
    g_assert_true(qtest_get_irq(qts, 6));
    g_assert_cmpuint(qtest_readl(qts, PWM_CH(3) + PWM_COUNT), ==, 2);
    qtest_writel(qts, PWM_CH(3) + PWM_COMPARE, 5);
    qtest_clock_step(qts, 999);
    g_assert_false(qtest_get_irq(qts, 6));
    g_assert_true(qtest_get_irq(qts, 7));
    g_assert_cmpuint(pwm_cpu_pending(qts), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, PWM_CH(3) + PWM_IRQ_PENDING), ==, 1);
    if (plic) {
        qtest_writel(qts, 0x20000000 + 4 * 90, 1);
        qtest_writel(qts, 0x20002008, BIT(90 % 32));
        g_assert_cmpuint(qtest_readl(qts, 0x20200004), ==, 90);
    }
    qtest_writel(qts, PWM + 0x10, BIT(3));
    if (plic) {
        qtest_writel(qts, 0x20200004, 90);
    }
    g_assert_cmpuint(pwm_cpu_pending(qts), ==, 0);

    qtest_writel(qts, PWM_CMU, PWM_GATES & ~BIT(12));
    qtest_clock_step(qts, 30000);
    g_assert_false(qtest_get_irq(qts, 6));
    g_assert_true(qtest_get_irq(qts, 7));
    g_assert_cmpuint(qtest_readl(qts, PWM + 0xffc), ==, 0);
    qtest_writel(qts, PWM_CMU, PWM_GATES);
    g_assert_cmpuint(qtest_readl(qts, PWM_CH(3) + PWM_COUNT), ==, 3);
    qtest_clock_step(qts, 7000);
    g_assert_true(qtest_get_irq(qts, 6));
    g_assert_false(qtest_get_irq(qts, 7));
    qtest_clock_step(qts, 4000);
    g_assert_true(qtest_get_irq(qts, 6));
    qtest_clock_step(qts, 1000);
    g_assert_false(qtest_get_irq(qts, 6));
    g_assert_true(qtest_get_irq(qts, 7));
    g_assert_cmpuint(pwm_cpu_pending(qts), ==, 1);
    if (plic) {
        g_assert_cmpuint(qtest_readl(qts, 0x20200004), ==, 90);
    }
    qtest_writel(qts, PWM_CMU, PWM_GATES & ~BIT(13));
    qtest_writel(qts, PWM_CMU, PWM_GATES);
    if (plic) {
        qtest_writel(qts, 0x20200004, 90);
    }
    g_assert_cmpuint(pwm_cpu_pending(qts), ==, 0);
    g_assert_false(qtest_get_irq(qts, 7));
    g_assert_cmpuint(qtest_readl(qts, PWM_CH(3) + PWM_PERIOD), ==, 0);
    qtest_quit(qts);
}

static void migrate(QTestState *source, QTestState *target)
{
    g_autofree char *dir = g_dir_make_tmp("artinchip-pwm-XXXXXX", NULL);
    g_autofree char *path = NULL;
    g_autofree char *uri = NULL;
    bool completed = false;

    g_assert_nonnull(dir);
    path = g_build_filename(dir, "migration", NULL);
    uri = g_strdup_printf("unix:%s", path);
    qtest_qmp_assert_success(target, "{'execute':'migrate-incoming',"
                            " 'arguments':{'uri':%s}}", uri);
    qtest_qmp_assert_success(source, "{'execute':'migrate',"
                            " 'arguments':{'uri':%s}}", uri);
    for (unsigned retry = 0; retry < 500; retry++) {
        QDict *result = qtest_qmp_assert_success_ref(
            target, "{'execute':'query-migrate'}");
        const char *status = qdict_get_try_str(result, "status");

        completed = g_strcmp0(status, "completed") == 0;
        g_assert_cmpstr(status, !=, "failed");
        qobject_unref(result);
        if (completed) {
            break;
        }
        g_usleep(10000);
    }
    g_assert_true(completed);
    unlink(path);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

static void pwm_migration(void)
{
    QTestState *source = pwm_start("");
    QTestState *target = pwm_start("-incoming defer");
    int64_t source_time;

    pwm_setup(source);
    qtest_irq_intercept_out_named(target, "/machine/soc/pwm", "pwm");
    source_time = qtest_clock_step(source, 2001);
    migrate(source, target);
    qtest_clock_set(target, source_time);
    g_assert_true(qtest_get_irq(target, 6));
    g_assert_cmpuint(qtest_readl(target, PWM_CH(3) + PWM_COUNT), ==, 2);
    qtest_clock_step(target, 999);
    g_assert_false(qtest_get_irq(target, 6));
    g_assert_true(qtest_get_irq(target, 7));
    g_assert_cmpuint(pwm_cpu_pending(target), ==, 1);
    qtest_quit(source);
    qtest_quit(target);
}

typedef struct XPWMBoard {
    const char *machine;
    const char *device;
    const char *signal;
    unsigned line;
    uint32_t pin_cfg;
    uint32_t base;
    uint32_t clock;
    uint32_t memory;
    uint32_t dma;
    uint32_t dma_clock;
    uint32_t dma_gates;
    unsigned request;
    unsigned divider;
    unsigned capacity;
} XPWMBoard;

static const XPWMBoard d126_xpwm = {
    .machine = D126_MACHINE,
    .device = "/machine/soc/xpwm0",
    .signal = "pwm",
    .base = 0x110c0000,
    .clock = 0x18020990,
    .memory = 0x30041000,
    .dma = 0x10000000,
    .dma_clock = 0x18020400,
    .dma_gates = BIT(21) | BIT(22) | BIT(24),
    .request = 40,
    .divider = 11,
    .capacity = 6,
};

static const XPWMBoard d33x_xpwm = {
    .machine = D33X_MACHINE,
    .device = "/machine/soc/gpio",
    .signal = "pin-out",
    .line = 2 * 32 + 6,
    .pin_cfg = 0x10700298,
    .base = 0x11240000,
    .clock = 0x18020990,
    .memory = 0x40001000,
    .dma = 0x10000000,
    .dma_clock = 0x18020400,
    .dma_gates = BIT(21) | BIT(22) | BIT(24),
    .request = 56,
    .divider = 23,
    .capacity = 9,
};

static QTestState *xpwm_start(const XPWMBoard *board, const char *options)
{
    QTestState *qts = qtest_initf("-M %s -bios none -nic none %s",
                                 board->machine, options);

    qtest_irq_intercept_out_named(qts, board->device, board->signal);
    if (board->pin_cfg) {
        qtest_writel(qts, board->pin_cfg, 8);
    }
    return qts;
}

static void xpwm_dma(gconstpointer opaque)
{
    const XPWMBoard *board = opaque;
    uint32_t base = board->base;
    uint32_t config = (board->divider << 16) | (2 << 8) | XPWM_FIFO_DMA;
    uint32_t data = board->memory + 0x100;
    const uint32_t pulse[] = { 80, 30, 2, 60, 15, 1 };
    const uint32_t task[] = {
        0xa1c86688, (2 << 28) | BIT(25) | (board->request << 16) |
                    (2 << 12) | BIT(10) | 1,
        128, data, base + XPWM_FIFO, sizeof(pulse), 0, 0xfffffffc,
    };
    QTestState *qts = xpwm_start(board, "");

    qtest_writel(qts, board->clock, XPWM_CMU_GATES);
    qtest_writel(qts, board->dma_clock, board->dma_gates);
    qtest_writel(qts, base, config);
    qtest_writel(qts, board->clock, BIT(24));
    for (unsigned index = 0; index < ARRAY_SIZE(pulse); index++) {
        qtest_writel(qts, data + index * 4, pulse[index]);
    }
    for (unsigned index = 0; index < ARRAY_SIZE(task); index++) {
        qtest_writel(qts, board->memory + index * 4, task[index]);
    }
    qtest_writel(qts, board->dma, BIT(2));
    qtest_writel(qts, board->dma + 0x108, board->memory);
    qtest_writel(qts, board->dma + 0x100, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmpuint(qtest_readl(qts, board->dma + 0x11c), ==, sizeof(pulse));
    qtest_writel(qts, board->clock, XPWM_CMU_GATES);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, base + XPWM_FIFO_COUNT), ==, 3 << 16);
    g_assert_cmpuint(qtest_readl(qts, board->dma + 0x11c), ==, 12);
    qtest_writel(qts, base, config | XPWM_ENABLE);
    g_assert_true(qtest_get_irq(qts, board->line));
    qtest_clock_step(qts, 29000);
    g_assert_true(qtest_get_irq(qts, board->line));
    qtest_clock_step(qts, 1000);
    g_assert_false(qtest_get_irq(qts, board->line));
    g_assert_cmpuint(qtest_readl(qts, board->dma + 0x11c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, board->dma + 0x40) & BIT(2), ==, BIT(2));
    qtest_clock_step(qts, 50000);
    g_assert_true(qtest_get_irq(qts, board->line));
    g_assert_cmpuint(qtest_readl(qts, base + XPWM_PULSES), ==, 1);
    qtest_clock_step(qts, 80000);
    g_assert_true(qtest_get_irq(qts, board->line));
    g_assert_cmpuint(qtest_readl(qts, base + XPWM_PULSES), ==, 2);
    qtest_clock_step(qts, 15000);
    g_assert_false(qtest_get_irq(qts, board->line));
    qtest_clock_step(qts, 45000);
    g_assert_false(qtest_get_irq(qts, board->line));
    g_assert_cmpuint(qtest_readl(qts, base + XPWM_PULSES), ==, 3);
    g_assert_cmphex(qtest_readl(qts, base + 8) & XPWM_FIFO_AVAIL, ==,
                    XPWM_FIFO_AVAIL);

    qtest_writel(qts, base, config & ~BIT(6));
    for (unsigned index = 0; index < board->capacity + 1; index++) {
        qtest_writel(qts, base + XPWM_FIFO, index + 1);
    }
    g_assert_cmphex(qtest_readl(qts, base + XPWM_FIFO_COUNT), ==,
                    board->capacity << 16);
    g_assert_cmphex(qtest_readl(qts, base + 8) & BIT(5), ==, BIT(5));
    qtest_writel(qts, base + 8, BIT(5));
    g_assert_cmphex(qtest_readl(qts, base + 8) & BIT(5), ==, 0);
    qtest_writel(qts, board->clock, 0);
    qtest_writel(qts, board->clock, XPWM_CMU_GATES);
    g_assert_cmphex(qtest_readl(qts, base + XPWM_FIFO_COUNT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + XPWM_PULSES), ==, 0);
    qtest_quit(qts);
}

static void xpwm_migration(gconstpointer opaque)
{
    const XPWMBoard *board = opaque;
    QTestState *source = xpwm_start(board, "");
    QTestState *target = xpwm_start(board, "-incoming defer");
    uint32_t config = (board->divider << 16) | BIT(4) | BIT(1);
    uint32_t base = board->base;
    int64_t source_time;

    qtest_writel(source, board->clock, XPWM_CMU_GATES);
    qtest_writel(source, base, config);
    qtest_writel(source, base + XPWM_FIFO, 80);
    qtest_writel(source, base + XPWM_FIFO, 30);
    qtest_writel(source, base + XPWM_FIFO, 2);
    qtest_writel(source, base, config | XPWM_ENABLE);
    qtest_writel(source, base + XPWM_FIFO, 40);
    source_time = qtest_clock_step(source, 25000);
    migrate(source, target);
    qtest_clock_set(target, source_time);
    g_assert_true(qtest_get_irq(target, board->line));
    g_assert_cmphex(qtest_readl(target, base + XPWM_FIFO_COUNT), ==, 1 << 16);
    qtest_writel(target, base + XPWM_FIFO, 12);
    qtest_writel(target, base + XPWM_FIFO, 1);
    qtest_clock_step(target, 5000);
    g_assert_false(qtest_get_irq(target, board->line));
    qtest_clock_step(target, 50000);
    g_assert_true(qtest_get_irq(target, board->line));
    qtest_clock_step(target, 80000);
    g_assert_true(qtest_get_irq(target, board->line));
    qtest_clock_step(target, 12000);
    g_assert_false(qtest_get_irq(target, board->line));
    qtest_clock_step(target, 28000);
    g_assert_cmpuint(qtest_readl(target, base + XPWM_PULSES), ==, 3);
    qtest_quit(source);
    qtest_quit(target);
}

static void gpt_trigger_compare(void)
{
    const char *gpio = "/machine/soc/gpio";
    const unsigned compare_pad = 4 * 32;
    const unsigned trigger_pad = compare_pad + 2;
    const uint32_t base = 0x11300000;
    const uint32_t status = base + 0x0c;
    const uint32_t pending = 0x20001004;
    const uint32_t trigger_irq = BIT(1);
    const uint32_t match_irqs = BIT(16) | BIT(17);
    QTestState *qts = qtest_init("-M " D33X_MACHINE " -bios none -nic none");

    qtest_irq_intercept_out_named(qts, gpio, "pin-out");
    qtest_writel(qts, 0x10700480, 8);
    qtest_writel(qts, 0x10700488, 8);
    qtest_writel(qts, 0x18020a00, XPWM_CMU_GATES);
    qtest_writel(qts, base + 4, 23);
    qtest_writel(qts, base + 0x14, 8);
    qtest_writel(qts, base + 0x40, 2);
    qtest_writel(qts, base + 0x44, 4);
    qtest_writel(qts, base + 0x4c, BIT(0) | BIT(8) | BIT(13));
    qtest_writel(qts, base + 8, match_irqs | trigger_irq | BIT(0));
    qtest_writel(qts, base, BIT(0) | BIT(8));
    qtest_clock_step(qts, 15000);
    g_assert_cmphex(qtest_readl(qts, status), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, base + 0x10), ==, 0);
    qtest_set_irq_in(qts, gpio, "pin-in", trigger_pad, 1);
    g_assert_cmphex(qtest_readl(qts, status), ==, trigger_irq);
    g_assert_cmphex(qtest_readl(qts, pending) & BIT(24), ==, BIT(24));
    qtest_writel(qts, 0x20000000 + 4 * 56, 1);
    qtest_writel(qts, 0x20002004, BIT(24));
    g_assert_cmpuint(qtest_readl(qts, 0x20200004), ==, 56);
    qtest_writel(qts, status, trigger_irq);
    qtest_writel(qts, 0x20200004, 56);
    g_assert_cmphex(qtest_readl(qts, pending) & BIT(24), ==, 0);
    qtest_clock_step(qts, 1000);
    g_assert_false(qtest_get_irq(qts, compare_pad));
    qtest_clock_step(qts, 1000);
    g_assert_true(qtest_get_irq(qts, compare_pad));
    g_assert_cmphex(qtest_readl(qts, status), ==, BIT(16));
    qtest_clock_step(qts, 2000);
    g_assert_false(qtest_get_irq(qts, compare_pad));
    g_assert_cmphex(qtest_readl(qts, status), ==, match_irqs);
    qtest_writel(qts, status, match_irqs);
    qtest_set_irq_in(qts, gpio, "pin-in", trigger_pad, 0);
    g_assert_cmpuint(qtest_readl(qts, base + 0x10), ==, 4);
    qtest_set_irq_in(qts, gpio, "pin-in", trigger_pad, 1);
    g_assert_cmpuint(qtest_readl(qts, base + 0x10), ==, 0);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, status), ==, match_irqs | 3);
    g_assert_cmphex(qtest_readl(qts, base), ==, 0x11000101);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    bool rv32;

    g_test_init(&argc, &argv, NULL);
    rv32 = !strcmp(qtest_get_arch(), "riscv32");
    if (qtest_has_machine(rv32 ? D133_MACHINE : D213_MACHINE)) {
        qtest_add_func("artinchip/pwm/waveform", pwm_waveform);
        qtest_add_func("artinchip/pwm/migration", pwm_migration);
    }
    if (qtest_has_machine(rv32 ? D126_MACHINE : D33X_MACHINE)) {
        const XPWMBoard *board = rv32 ? &d126_xpwm : &d33x_xpwm;

        qtest_add_data_func("artinchip/xpwm/dma", board, xpwm_dma);
        qtest_add_data_func("artinchip/xpwm/migration", board, xpwm_migration);
        if (!rv32) {
            qtest_add_func("artinchip/gpt/trigger-compare", gpt_trigger_compare);
        }
    }
    return g_test_run();
}
