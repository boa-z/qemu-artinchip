# SPDX-License-Identifier: GPL-2.0-or-later

import os
import shutil
import subprocess

from qemu_test import QemuSystemTest, wait_for_console_pattern


class THeadC907FD(QemuSystemTest):
    timeout = 15

    def test_bare_metal(self):
        self.set_machine('virt')
        self.require_accelerator('tcg')
        gcc = (os.getenv('QEMU_TEST_RISCV64_GCC') or
               shutil.which('riscv64-unknown-elf-gcc') or
               shutil.which('riscv64-linux-gnu-gcc'))
        if not gcc:
            self.skipTest('RISC-V cross compiler is unavailable')

        source = self.data_file('riscv64', 'thead_c907fd.S')
        firmware = self.scratch_file('thead-c907fd.elf')
        subprocess.run([gcc, '-march=rv64imafdc_zicsr', '-mabi=lp64d',
                        '-nostdlib', '-static', '-no-pie',
                        '-Wl,-n,-Ttext=0x80000000,--build-id=none',
                        '-o', firmware, source], check=True)
        self.vm.set_console()
        self.vm.add_args('-cpu', 'thead-c907fd', '-bios', 'none', '-device',
                         f'loader,file={firmware},cpu-num=0')
        self.vm.launch()
        wait_for_console_pattern(self, 'C907FD PASS',
                                 failure_message='C907FD FAIL')


if __name__ == '__main__':
    QemuSystemTest.main()
