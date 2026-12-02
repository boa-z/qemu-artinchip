/*
 * QTest testcase for vga cards
 *
 * Copyright (c) 2014 Red Hat, Inc
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"
#include "hw/display/bochs-vbe.h"
#include "libqos/pci-pc.h"
#include "libqtest.h"

static void pci_multihead(void)
{
    QTestState *qts;

    qts = qtest_init("-vga none -device VGA -device secondary-vga");
    qtest_quit(qts);
}

static void test_vga(gconstpointer data)
{
    QTestState *qts;

    qts = qtest_initf("-vga none -device %s", (const char *)data);
    qtest_quit(qts);
}

#ifdef CONFIG_PIXMAN
static void test_bochs_ppm(void)
{
    enum { WIDTH = 65, HEIGHT = 64 };
    const char header[] = "P6\n65 64\n255\n";
    const uint8_t colors[][3] = { { 0xff, 0x00, 0x00 }, { 0x00, 0xff, 0x00 } };
    g_autofree char *filename = NULL;
    g_autofree char *image = NULL;
    size_t size;
    QTestState *qts = qtest_init("-M q35 -vga none "
                                "-device bochs-display,addr=02.0,romfile=");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(2, 0));
    QPCIBar fb, mmio;
    uint8_t row[WIDTH][4];
    int fd;

    g_assert_nonnull(dev);
    fb = qpci_iomap(dev, 0, NULL);
    mmio = qpci_iomap(dev, 2, NULL);
    qpci_device_enable(dev);
    qpci_io_writew(dev, mmio, PCI_VGA_BOCHS_OFFSET + 2 * VBE_DISPI_INDEX_XRES,
                   WIDTH);
    qpci_io_writew(dev, mmio, PCI_VGA_BOCHS_OFFSET + 2 * VBE_DISPI_INDEX_YRES,
                   HEIGHT);
    qpci_io_writew(dev, mmio, PCI_VGA_BOCHS_OFFSET + 2 * VBE_DISPI_INDEX_BPP,
                   32);
    qpci_io_writew(dev, mmio, PCI_VGA_BOCHS_OFFSET + 2 * VBE_DISPI_INDEX_ENABLE,
                   VBE_DISPI_ENABLED);

    for (unsigned y = 0; y < HEIGHT; y++) {
        const uint8_t *rgb = colors[y % ARRAY_SIZE(colors)];

        for (unsigned x = 0; x < WIDTH; x++) {
            row[x][0] = rgb[2];
            row[x][1] = rgb[1];
            row[x][2] = rgb[0];
            row[x][3] = 0;
        }
        qpci_memwrite(dev, fb, y * sizeof(row), row, sizeof(row));
    }

    fd = g_file_open_tmp("qtest-bochs-ppm-XXXXXX", &filename, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qtest_qmp_assert_success(qts, "{'execute':'screendump', 'arguments':"
                            "{'filename': %s, 'format': 'ppm'}}", filename);
    g_assert_true(g_file_get_contents(filename, &image, &size, NULL));
    g_assert_cmpint(g_unlink(filename), ==, 0);
    g_assert_cmpuint(size, ==, sizeof(header) - 1 + WIDTH * HEIGHT * 3);
    g_assert_cmpmem(image, sizeof(header) - 1, header, sizeof(header) - 1);
    for (unsigned y = 0; y < HEIGHT; y++) {
        const uint8_t *rgb = colors[y % ARRAY_SIZE(colors)];
        const char *scanline = image + sizeof(header) - 1 + y * WIDTH * 3;

        for (unsigned x = 0; x < WIDTH; x++) {
            g_assert_cmpmem(scanline + x * 3, 3, rgb, 3);
        }
    }

    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}
#endif

int main(int argc, char **argv)
{
    static const char *devices[] = {
        "cirrus-vga",
        "VGA",
        "secondary-vga",
        "virtio-gpu-pci",
        "virtio-vga"
    };

    g_test_init(&argc, &argv, NULL);

    for (int i = 0; i < ARRAY_SIZE(devices); i++) {
        if (qtest_has_device(devices[i])) {
            char *testpath = g_strdup_printf("/display/pci/%s", devices[i]);
            qtest_add_data_func(testpath, devices[i], test_vga);
            g_free(testpath);
        }
    }

    if (qtest_has_device("secondary-vga")) {
        qtest_add_func("/display/pci/multihead", pci_multihead);
    }

#ifdef CONFIG_PIXMAN
    if (qtest_has_machine("q35") && qtest_has_device("bochs-display")) {
        qtest_add_func("/display/pci/bochs-ppm", test_bochs_ppm);
    }
#endif

    return g_test_run();
}
