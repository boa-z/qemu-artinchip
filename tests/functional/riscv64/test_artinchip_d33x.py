# SPDX-License-Identifier: GPL-2.0-or-later

import os
from pathlib import Path
import shutil
import subprocess
import time

from qemu_test import (QemuSystemTest, exec_command_and_wait_for_pattern,
                       wait_for_console_pattern)


class ArtInChipD33x(QemuSystemTest):
    timeout = 90

    def build_boot_rom(self):
        gcc = (os.getenv('QEMU_TEST_RISCV64_GCC') or
               shutil.which('riscv64-unknown-elf-gcc') or
               shutil.which('riscv64-linux-gnu-gcc'))
        if not gcc:
            self.skipTest('RISC-V cross compiler is unavailable')

        objcopy = subprocess.check_output([gcc, '-print-prog-name=objcopy'],
                                          text=True).strip()
        source = Path(self.data_file()).parents[1] / 'roms' / 'artinchip-demo88'
        elf = self.scratch_file('d33x-rom.elf')
        rom = self.scratch_file('d33x-rom.bin')
        subprocess.run([gcc, '-DARTINCHIP_D33X_ROM',
                        '-march=rv64imac_zicsr_zifencei',
                        '-mabi=lp64', '-Os', '-ffreestanding', '-fno-pie',
                        '-fno-stack-protector', '-nostdlib', '-static',
                        '-Wl,--build-id=none', '-T', source / 'demo88.ld',
                        source / 'start.S', source / 'boot.c', '-o', elf],
                       check=True)
        subprocess.run([objcopy, '-O', 'binary', elf, rom], check=True)
        return rom

    def launch_with_nand(self, image, rom, *args):
        self.set_machine('artinchip-d33x-demo132-nand')
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args('-bios', rom, '-drive',
                         f'if=none,id=nand,format=raw,snapshot=on,file={image}',
                         '-device', 'w25n01gv,bus=qspi0,drive=nand', *args)
        self.vm.launch()

    def test_vendor_nand_pbp2(self):
        image = os.getenv('QEMU_TEST_D33X_NAND')
        if not image:
            self.skipTest('Set QEMU_TEST_D33X_NAND to a stock NAND backend')
        self.launch_with_nand(image, self.build_boot_rom())
        for marker in ('D33x boot ROM: SPI NAND PBP2', 'Pre-Boot Program',
                       'Going to init DDR3.', 'DRAM CLK : 936 MHz'):
            wait_for_console_pattern(self, marker)
        self.skipTestIfNoHMP()
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            control = self.vm.cmd('human-monitor-command',
                                  command_line='xp /1wx 0x18500094')
            if control.strip().endswith(': 0x1ff0fc01'):
                break
            time.sleep(0.05)
        else:
            self.fail('PBP2 did not start ZQ calibration')
        for address, expected in ((0x18400004, 1), (0x18500098, 0x80db),
                                  (0x1850009c, 0x80aa), (0x18500164, 0)):
            value = self.vm.cmd('human-monitor-command',
                                command_line=f'xp /1wx {address:#x}')
            self.assertTrue(value.strip().endswith(f': {expected:#010x}'),
                            value)

    def test_invalid_nand_table(self):
        image = self.scratch_file('bad-nand.raw')
        with open(image, 'wb') as flash:
            flash.write(b'\xff' * 2112)
            flash.truncate(65536 * 2112)
        self.launch_with_nand(image, self.build_boot_rom())
        wait_for_console_pattern(self, 'D33x boot ROM: invalid NAND page table')

    def test_vendor_spl_linux_shell(self):
        image = os.getenv('QEMU_TEST_D33X_NAND')
        spl = os.getenv('QEMU_TEST_D33X_SPL')
        rom = os.getenv('QEMU_TEST_D33X_SPL_ROM')
        if not (image and spl and rom):
            self.skipTest('Set QEMU_TEST_D33X_NAND, QEMU_TEST_D33X_SPL and '
                          'QEMU_TEST_D33X_SPL_ROM for the SPL diagnostic')
        self.launch_with_nand(image, rom, '-device',
                              f'loader,file={spl},addr=0x40060100,force-raw=on',
                              '-global', 'artinchip-gpai.input-code=1335')
        for marker in ('U-Boot SPL', 'Starting kernel', 'ArtInChip GPAI Loaded',
                       'VFS: Mounted root (ubifs filesystem)', '[aic@] #'):
            wait_for_console_pattern(self, marker,
                                     failure_message='unhandled signal 11')
        output = exec_command_and_wait_for_pattern(self, 'cat /proc/mounts',
                                                   '[aic@] #')
        self.assertIn(b'ubi0:rootfs / ubifs rw,', output)
        output = exec_command_and_wait_for_pattern(
            self, 'cat /sys/bus/iio/devices/iio:device*/in_voltage15_raw',
            '[aic@] #')
        self.assertIn(b'1335', output.splitlines())
        output = exec_command_and_wait_for_pattern(self,
                                                   'devmem 0x09050ffc 32',
                                                   '[aic@] #')
        self.assertIn(b'0x00000100', output.splitlines())


if __name__ == '__main__':
    QemuSystemTest.main()
