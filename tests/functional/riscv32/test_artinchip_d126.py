# SPDX-License-Identifier: GPL-2.0-or-later

import os
from pathlib import Path
import shutil
import subprocess
import time

from qemu_test import QemuSystemTest, wait_for_console_pattern
from qemu_test import exec_command_and_wait_for_pattern


class ArtInChipD126(QemuSystemTest):
    timeout = 90

    def _launch(self, image):
        gcc = shutil.which('riscv64-unknown-elf-gcc')
        objcopy = shutil.which('riscv64-unknown-elf-objcopy')
        if not gcc or not objcopy:
            self.skipTest('RISC-V bare-metal toolchain is unavailable')

        source = Path(self.data_file()).parents[1] / 'roms' / 'artinchip-demo88'
        elf = self.scratch_file('d126-rom.elf')
        rom = self.scratch_file('d126-rom.bin')
        subprocess.run([gcc, '-DARTINCHIP_D126_ROM', '-march=rv32imac_zifencei',
                        '-mabi=ilp32', '-Os', '-ffreestanding', '-nostdlib',
                        '-Wl,--build-id=none', '-T', source / 'demo88.ld',
                        source / 'start.S', source / 'boot.c', '-o', elf],
                       check=True)
        subprocess.run([objcopy, '-O', 'binary', elf, rom], check=True)

        self.set_machine('artinchip-d126-demo124-nor')
        self.require_accelerator('tcg')
        self.vm.set_console()
        drive = f'if=none,id=nor,format=raw,snapshot=on,file={image}'
        self.vm.add_args('-accel', 'tcg', '-bios', rom, '-audio', 'driver=none',
                         '-drive', drive,
                         '-device', 'w25q128,bus=qspi0,drive=nor')
        self.vm.launch()

    def _wait_for_shell(self, watchdog=False):
        markers = ['D126 boot ROM: SPI NOR PBP2', 'Psram_init done.',
                   'tinySPL (full)', 'FDT CRC32 verify OK.',
                   'Welcome to ArtInChip Luban-Lite']
        if watchdog:
            markers.append('Reset action: Watchdog-Reset')
        for marker in [*markers, 'aic />']:
            wait_for_console_pattern(self, marker)

    def _check_scanout(self):
        screenshot = Path(self.scratch_file('scanout.ppm'))
        for _ in range(20):
            self.vm.cmd('screendump', filename=str(screenshot))
            ppm = screenshot.read_bytes()
            magic, dimensions, maximum, pixels = ppm.split(b'\n', 3)
            if (magic, dimensions, maximum) == (b'P6', b'1024 600', b'255'):
                if pixels != pixels[:3] * (1024 * 600):
                    self.assertEqual(len(pixels), 1024 * 600 * 3)
                    return
            time.sleep(0.25)
        self.fail('Expected a non-uniform 1024x600 DSI scanout')

    def test_vendor_nor_reset(self):
        image = os.environ.get('QEMU_TEST_D126_NOR')
        if not image:
            self.skipTest('Set QEMU_TEST_D126_NOR to a stock D126 NOR image')
        self._launch(image)
        self._wait_for_shell()
        exec_command_and_wait_for_pattern(self, 'date 2025 1 1 12 34 0',
                                          'now: Wed Jan  1 12:34:00 2025')
        wait_for_console_pattern(self, 'aic />')
        exec_command_and_wait_for_pattern(self, 'cat /data/readme.txt',
                                          'This is a file that stored in /data')
        self._check_scanout()
        self.vm.cmd('system_reset')
        self._wait_for_shell()
        exec_command_and_wait_for_pattern(self, 'date',
                                          'local time: Wed Jan  1 12:')
        wait_for_console_pattern(self, 'aic />')
        exec_command_and_wait_for_pattern(self, 'test_wdt -s 2',
                                          'set timeout: 2')
        self._wait_for_shell(watchdog=True)

    def test_corrupt_boot_resources(self):
        image = self.scratch_file('bad-nor.raw')
        with open(image, 'wb') as flash:
            flash.write(b'AIC ')
            flash.truncate(16 * 1024 * 1024)
        self._launch(image)
        wait_for_console_pattern(self,
                                 'D126 boot ROM: invalid NOR boot resources')


if __name__ == '__main__':
    QemuSystemTest.main()
