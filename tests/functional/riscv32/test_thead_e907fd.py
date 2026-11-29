# SPDX-License-Identifier: GPL-2.0-or-later

import shutil
import subprocess

from qemu_test import QemuSystemTest, wait_for_console_pattern


class THeadE907(QemuSystemTest):
    timeout = 15

    def run_bare_metal(self, variant):
        self.set_machine('virt')
        self.require_accelerator('tcg')
        gcc = shutil.which('riscv64-unknown-elf-gcc')
        if not gcc:
            self.skipTest('RISC-V bare-metal toolchain is unavailable')

        cpu = f'thead-e907{variant}'
        source = self.data_file('riscv32', f'thead_e907{variant}.S')
        firmware = self.scratch_file(f'{cpu}.elf')
        subprocess.run([gcc, '-march=rv32imafdc_zicsr', '-mabi=ilp32d',
                        '-nostdlib', '-Wl,-n,-Ttext=0x80000000,--build-id=none',
                        '-o', firmware, source], check=True)
        self.vm.set_console()
        self.vm.add_args('-accel', 'tcg', '-cpu', cpu,
                         '-bios', 'none', '-device',
                         f'loader,file={firmware},cpu-num=0')
        self.vm.launch()
        marker = f'E907{variant.upper()}'
        wait_for_console_pattern(self, f'{marker} PASS',
                                 failure_message=f'{marker} FAIL')

    def test_double_precision(self):
        self.run_bare_metal('fd')

    def test_single_precision(self):
        self.run_bare_metal('f')


if __name__ == '__main__':
    QemuSystemTest.main()
