/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqos/i2c.h"

#define GT_PATH "/machine/peripheral/touch"
#define GT_CONFIG 0x8047
#define GT_STATUS 0x814e
#define GT_POINT 0x814f
#define IMX25_GPIO1_PSR  0x53fcc008
#define IMX25_GPIO1_ICR1 0x53fcc00c
#define IMX25_GPIO1_ISR  0x53fcc018

static void gt_read(QI2CDevice *dev, uint16_t reg, uint8_t *buf, size_t len)
{
    uint8_t address[] = { reg >> 8, reg };

    qi2c_send(dev, address, sizeof(address));
    qi2c_recv(dev, buf, len);
}

static uint8_t gt_status(QI2CDevice *dev)
{
    uint8_t status;

    gt_read(dev, GT_STATUS, &status, 1);
    return status;
}

static void gt_write8(QI2CDevice *dev, uint16_t reg, uint8_t value)
{
    uint8_t packet[] = { reg >> 8, reg, value };

    qi2c_send(dev, packet, sizeof(packet));
}

static void gt_press(QTestState *qts)
{
    qtest_qmp_assert_success(qts,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'abs','data':{'axis':'x','value':16384}},"
        "{'type':'abs','data':{'axis':'y','value':8192}},"
        "{'type':'btn','data':{'button':'left','down':true}}]}}");
}

static void gt_release(QTestState *qts)
{
    qtest_qmp_assert_success(qts,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'btn','data':{'button':'left','down':false}}]}}");
}

static void test_config(void *obj, void *data, QGuestAllocator *alloc)
{
    QI2CDevice *dev = obj;
    uint8_t product[11], config[186];
    uint8_t sum = 0;

    gt_write8(dev, 0x8144, 0);
    gt_write8(dev, 0x814a, 0);
    gt_read(dev, 0x8140, product, sizeof(product));
    g_assert_cmpmem(product, 4, "911", 4);
    g_assert_cmphex(lduw_le_p(product + 4), ==, 0x1234);
    g_assert_cmpuint(lduw_le_p(product + 6), ==, 800);
    g_assert_cmpuint(lduw_le_p(product + 8), ==, 480);
    g_assert_cmpuint(product[10], ==, 5);
    gt_read(dev, GT_CONFIG, config, sizeof(config));
    g_assert_cmpuint(lduw_le_p(config + 1), ==, 800);
    g_assert_cmpuint(lduw_le_p(config + 3), ==, 480);
    for (size_t index = 0; index < sizeof(config) - 1; index++) {
        sum += config[index];
    }
    g_assert_cmphex(sum, ==, 0);
    gt_write8(dev, GT_CONFIG + 1, 0x40);
    gt_write8(dev, GT_CONFIG + 2, 0x01);
    gt_write8(dev, 0x8100, 1);
    gt_read(dev, GT_CONFIG + 1, product, 2);
    g_assert_cmpuint(lduw_le_p(product), ==, 800);
    gt_press(dev->bus->qts);
    g_assert_cmphex(gt_status(dev), ==, 0x81);
    gt_read(dev, GT_POINT, product, sizeof(product));
    g_assert_cmpuint(lduw_le_p(product + 1), ==, 400);
    gt_release(dev->bus->qts);
    gt_write8(dev, GT_STATUS, 0);
    qtest_clock_step(dev->bus->qts, 20000000);
    gt_write8(dev, GT_STATUS, 0);
    gt_write8(dev, 0x80ff, config[184] + config[1] + config[2] - 0x41);
    gt_write8(dev, 0x8100, 1);
    gt_press(dev->bus->qts);
    qtest_clock_step(dev->bus->qts, 20000000);
    g_assert_cmphex(gt_status(dev), ==, 0x81);
    gt_read(dev, GT_POINT, product, sizeof(product));
    g_assert_cmpuint(lduw_le_p(product + 1), ==, 160);
}

static void test_frames(void *obj, void *data, QGuestAllocator *alloc)
{
    QI2CDevice *dev = obj;
    QTestState *qts = dev->bus->qts;
    uint8_t point[8];

    qtest_irq_intercept_out_named(qts, GT_PATH, "irq");
    g_assert_cmphex(gt_status(dev), ==, 0);
    gt_press(qts);
    g_assert_cmphex(gt_status(dev), ==, 0x81);
    g_assert_true(qtest_get_irq(qts, 0));
    gt_read(dev, GT_POINT, point, sizeof(point));
    g_assert_cmpuint(lduw_le_p(point + 1), ==, 400);
    g_assert_cmpuint(lduw_le_p(point + 3), ==, 120);
    g_assert_cmpuint(lduw_le_p(point + 5), ==, 1);
    gt_release(qts);
    qtest_clock_step(qts, 20000000);
    g_assert_cmphex(gt_status(dev), ==, 0x81);
    gt_write8(dev, GT_STATUS, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, 20000000);
    g_assert_cmphex(gt_status(dev), ==, 0x80);
    gt_write8(dev, GT_STATUS, 0);
    g_assert_false(qtest_get_irq(qts, 0));
}

static bool gt_irq_level(QTestState *qts, bool gpio)
{
    return gpio ? qtest_readl(qts, IMX25_GPIO1_PSR) & 1 :
                  qtest_get_irq(qts, 0);
}

static void test_irq_modes(void *obj, void *data, QGuestAllocator *alloc)
{
    QI2CDevice *dev = obj;
    QTestState *qts = dev->bus->qts;
    bool gpio = strstr(qos_get_current_command_line(), "-M imx25-pdk ");
    uint8_t config[186];

    if (gpio) {
        qtest_qmp_assert_success(qts, "{'execute':'qom-set','arguments':{"
             "'path':%s,'property':'irq[0]',"
             "'value':'/machine/soc/gpio[0]/unnamed-gpio-in[0]'}}", GT_PATH);
    } else {
        qtest_irq_intercept_out_named(qts, GT_PATH, "irq");
    }
    gt_read(dev, GT_CONFIG, config, sizeof(config));
    for (unsigned mode = 0; mode < 4; mode++) {
        bool active = mode == 0 || mode == 3;

        config[184] += config[6] - mode;
        config[6] = mode;
        gt_write8(dev, GT_CONFIG + 6, mode);
        gt_write8(dev, 0x80ff, config[184]);
        gt_write8(dev, 0x8100, 1);
        g_assert_cmpint(gt_irq_level(qts, gpio), ==, !active);
        if (gpio) {
            qtest_writel(qts, IMX25_GPIO1_ICR1, active ? 2 : 3);
            qtest_writel(qts, IMX25_GPIO1_ISR, 1);
        }
        gt_press(qts);
        g_assert_cmphex(gt_status(dev), ==, 0x81);
        g_assert_cmpint(gt_irq_level(qts, gpio), ==, active);
        if (gpio) {
            g_assert_cmphex(qtest_readl(qts, IMX25_GPIO1_ISR) & 1, ==, 1);
            qtest_writel(qts, IMX25_GPIO1_ISR, 1);
            qtest_clock_step(qts, 7000000);
            g_assert_cmphex(qtest_readl(qts, IMX25_GPIO1_ISR) & 1, ==, 0);
            qtest_clock_step(qts, 1000000);
            g_assert_cmpint(qtest_readl(qts, IMX25_GPIO1_ISR) & 1,
                            ==, mode < 2);
        }
        gt_write8(dev, GT_STATUS, 0);
        g_assert_cmpint(gt_irq_level(qts, gpio), ==, !active);
        if (gpio) {
            qtest_writel(qts, IMX25_GPIO1_ISR, 1);
            qtest_clock_step(qts, 16000000);
            g_assert_cmphex(qtest_readl(qts, IMX25_GPIO1_ISR) & 1, ==, 0);
        }
        gt_release(qts);
        g_assert_cmphex(gt_status(dev), ==, 0x80);
        gt_write8(dev, GT_STATUS, 0);
    }
}

static void gt_begin(QTestState *qts, int slot)
{
    qtest_qmp_assert_success(qts,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'mtt','data':{'type':'begin','slot':%d,'tracking-id':%d,"
        "'axis':'x','value':0}},"
        "{'type':'mtt','data':{'type':'data','slot':%d,'tracking-id':%d,"
        "'axis':'x','value':%d}},"
        "{'type':'mtt','data':{'type':'data','slot':%d,'tracking-id':%d,"
        "'axis':'y','value':%d}}]}}", slot, slot, slot, slot, slot * 2048,
        slot, slot, slot * 4096);
}

static void gt_finish(QTestState *qts, int slot, const char *type)
{
    qtest_qmp_assert_success(qts,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'mtt','data':{'type':%s,'slot':%d,'tracking-id':-1,"
        "'axis':'x','value':0}}]}}", type, slot);
}

static void test_configured_report(void *obj, void *data,
                                   QGuestAllocator *alloc)
{
    QI2CDevice *dev = obj;
    QTestState *qts = dev->bus->qts;
    uint8_t packet[188] = { GT_CONFIG >> 8, GT_CONFIG & 0xff };
    uint8_t *config = packet + 2;
    uint8_t point[8];

    gt_read(dev, GT_CONFIG, config, 186);
    config[0] = 'B';
    config[5] = 1;
    config[6] = 0xc8;
    config[0x8056 - GT_CONFIG] = 10;
    config[184] = 0;
    for (size_t index = 0; index < 184; index++) {
        config[184] -= config[index];
    }
    config[185] = 1;
    qi2c_send(dev, packet, sizeof(packet));
    gt_begin(qts, 2);
    g_assert_cmphex(gt_status(dev), ==, 0x81);
    gt_read(dev, GT_POINT, point, sizeof(point));
    g_assert_cmpuint(point[0], ==, 0);
    g_assert_cmpuint(lduw_le_p(point + 1), ==, 599);
    g_assert_cmpuint(lduw_le_p(point + 3), ==, 419);
    gt_begin(qts, 3);
    gt_finish(qts, 2, "end");
    gt_write8(dev, GT_STATUS, 0);
    qtest_clock_step(qts, 14000000);
    g_assert_cmphex(gt_status(dev), ==, 0);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(gt_status(dev), ==, 0x80);
}

static void test_multitouch(void *obj, void *data, QGuestAllocator *alloc)
{
    QI2CDevice *dev = obj;
    QTestState *qts = dev->bus->qts;
    uint8_t frame[5 * 8];

    for (unsigned slot = 0; slot < 5; slot++) {
        gt_begin(qts, slot);
        qtest_clock_step(qts, 20000000);
        g_assert_cmphex(gt_status(dev), ==, 0x81 + slot);
        gt_read(dev, GT_POINT, frame, (slot + 1) * 8);
        for (unsigned id = 0; id <= slot; id++) {
            g_assert_cmpuint(frame[id * 8], ==, id);
            g_assert_cmpuint(lduw_le_p(frame + id * 8 + 1), ==, id * 50);
            g_assert_cmpuint(lduw_le_p(frame + id * 8 + 3), ==, id * 60);
        }
        gt_write8(dev, GT_STATUS, 0);
    }
    gt_begin(qts, 5);
    qtest_clock_step(qts, 20000000);
    g_assert_cmphex(gt_status(dev), ==, 0);
    gt_finish(qts, 1, "cancel");
    qtest_clock_step(qts, 20000000);
    g_assert_cmphex(gt_status(dev), ==, 0x84);
    gt_read(dev, GT_POINT, frame, 4 * 8);
    g_assert_cmpuint(frame[8], ==, 2);
    gt_write8(dev, GT_STATUS, 0);
    gt_begin(qts, 5);
    qtest_clock_step(qts, 20000000);
    g_assert_cmphex(gt_status(dev), ==, 0x85);
    gt_read(dev, GT_POINT, frame, sizeof(frame));
    g_assert_cmpuint(frame[8], ==, 1);
    g_assert_cmpuint(lduw_le_p(frame + 9), ==, 250);
}

static void test_strap_sleep(void *obj, void *data, QGuestAllocator *alloc)
{
    QI2CDevice *dev = obj;
    QTestState *qts = dev->bus->qts;
    uint8_t product[4];

    for (unsigned level = 0; level < 2; level++) {
        qtest_set_irq_in(qts, GT_PATH, "reset-drive", 0, 0);
        qtest_set_irq_in(qts, GT_PATH, "int-drive", 0, level);
        qtest_clock_step(qts, 11000000);
        qtest_set_irq_in(qts, GT_PATH, "reset-drive", 0, 1);
        qtest_clock_step(qts, 60000000);
        dev->addr = level ? 0x14 : 0x5d;
        gt_read(dev, 0x8140, product, sizeof(product));
        g_assert_cmpmem(product, sizeof(product), "911", 4);
    }
    qtest_set_irq_in(qts, GT_PATH, "int-drive", 0, 0);
    gt_write8(dev, 0x8040, 5);
    gt_press(qts);
    gt_release(qts);
    qtest_clock_step(qts, 60000000);
    qtest_set_irq_in(qts, GT_PATH, "int-drive", 0, 1);
    qtest_clock_step(qts, 3000000);
    qtest_set_irq_in(qts, GT_PATH, "int-drive", 0, 0);
    for (unsigned index = 0; index < 3; index++) {
        g_assert_cmphex(gt_status(dev), ==, 0x80);
        gt_write8(dev, GT_STATUS, 0);
        qtest_clock_step(qts, 20000000);
    }
    g_assert_cmphex(gt_status(dev), ==, 0);
    gt_press(qts);
    g_assert_cmphex(gt_status(dev), ==, 0x81);
    qos_invalidate_command_line();
}

static void test_migration(void *obj, void *data, QGuestAllocator *alloc)
{
    QI2CDevice *source = obj;
    QTestState *qts = source->bus->qts;
    g_autofree char *directory = g_dir_make_tmp("gt911-migrate-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(directory, "socket", NULL);
    g_autofree char *uri = g_strdup_printf("unix:%s", path);
    QTestState *target = qtest_initf("%s -incoming %s",
                                     qos_get_current_command_line(), uri);
    QI2CDevice *dev = qos_allocate_objects(target, &alloc);
    uint8_t point[16];
    uint8_t watchdog[2];

    gt_read(source, 0x8040, watchdog, sizeof(watchdog));
    g_assert_cmphex(watchdog[1], ==, 0);
    gt_write8(source, 0x8041, 0xaa);
    gt_write8(source, 0x8040, 0xaa);
    gt_begin(qts, 0);
    gt_begin(qts, 2);
    g_assert_cmphex(gt_status(source), ==, 0x81);
    qtest_qmp_assert_success(qts, "{'execute':'migrate',"
                             "'arguments':{'uri':%s}}", uri);
    qtest_qmp_eventwait(target, "RESUME");
    gt_read(dev, 0x8040, watchdog, sizeof(watchdog));
    g_assert_cmphex(watchdog[0], ==, 0);
    g_assert_cmphex(watchdog[1], ==, 0xaa);
    g_assert_cmphex(gt_status(dev), ==, 0x81);
    gt_write8(dev, GT_STATUS, 0);
    qtest_clock_step(target, 20000000);
    g_assert_cmphex(gt_status(dev), ==, 0x82);
    gt_read(dev, GT_POINT, point, sizeof(point));
    g_assert_cmphex(point[8], ==, 2);
    g_assert_cmpuint(lduw_le_p(point + 9), ==, 100);
    gt_write8(dev, GT_STATUS, 0);
    gt_finish(target, 0, "end");
    qtest_clock_step(target, 20000000);
    g_assert_cmphex(gt_status(dev), ==, 0x81);
    gt_read(dev, GT_POINT, point, 8);
    g_assert_cmphex(point[0], ==, 2);
    qtest_set_irq_in(target, GT_PATH, "reset-drive", 0, 0);
    qtest_set_irq_in(target, GT_PATH, "reset-drive", 0, 1);
    gt_read(dev, 0x8040, watchdog, sizeof(watchdog));
    g_assert_cmphex(watchdog[1], ==, 0);
    qtest_quit(target);
    unlink(path);
    g_assert_cmpint(rmdir(directory), ==, 0);
    qos_invalidate_command_line();
}

static void gt911_register_nodes(void)
{
    QOSGraphEdgeOptions opts = {
        .extra_device_opts = "id=touch,address=0x5d,width=800,height=480,"
                             "sensor-id=5,firmware-version=0x1234",
    };

    add_qi2c_address(&opts, &(QI2CAddress) { 0x5d });
    qos_node_create_driver("gt911", i2c_device_create);
    qos_node_consumes("gt911", "i2c-bus", &opts);
    qos_add_test("config", "gt911", test_config, NULL);
    qos_add_test("frames", "gt911", test_frames, NULL);
    qos_add_test("irq-modes", "gt911", test_irq_modes, NULL);
    qos_add_test("configured-report", "gt911", test_configured_report, NULL);
    qos_add_test("multitouch", "gt911", test_multitouch, NULL);
    qos_add_test("strap-sleep", "gt911", test_strap_sleep, NULL);
    qos_add_test("migration", "gt911", test_migration, NULL);
}

libqos_init(gt911_register_nodes);
