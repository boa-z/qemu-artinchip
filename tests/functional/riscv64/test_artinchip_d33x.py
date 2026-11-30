# SPDX-License-Identifier: GPL-2.0-or-later

import os
from pathlib import Path
import shutil
import subprocess
import time

from qemu_test import QemuSystemTest, wait_for_console_pattern


class ArtInChipD33x(QemuSystemTest):
    timeout = 30

    def launch_with_nand(self, image):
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

        self.set_machine('artinchip-d33x-demo132-nand')
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args('-bios', rom, '-drive',
                         f'if=none,id=nand,format=raw,snapshot=on,file={image}',
                         '-device', 'w25n01gv,bus=qspi0,drive=nand')
        self.vm.launch()

    def test_vendor_nand_pbp2(self):
        image = os.getenv('QEMU_TEST_D33X_NAND')
        if not image:
            self.skipTest('Set QEMU_TEST_D33X_NAND to a stock NAND backend')
        self.launch_with_nand(image)
        for marker in ('D33x boot ROM: SPI NAND PBP2', 'Pre-Boot Program',
                       'Going to init DDR3.', 'DRAM CLK : 936 MHz'):
            wait_for_console_pattern(self, marker)
        self.skipTestIfNoHMP()
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            status = self.vm.cmd('human-monitor-command',
                                 command_line='xp /1wx 0x18400004')
            if status.strip().endswith(': 0x00000001'):
                return
            time.sleep(0.05)
        self.fail('PBP2 did not bring the DDR controller into normal mode')

    def test_invalid_nand_table(self):
        image = self.scratch_file('bad-nand.raw')
        with open(image, 'wb') as flash:
            flash.write(b'\xff' * 2112)
            flash.truncate(65536 * 2112)
        self.launch_with_nand(image)
        wait_for_console_pattern(self, 'D33x boot ROM: invalid NAND page table')


if __name__ == '__main__':
    QemuSystemTest.main()
