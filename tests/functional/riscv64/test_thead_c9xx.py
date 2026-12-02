# SPDX-License-Identifier: GPL-2.0-or-later

import os
import shutil
import subprocess

from migration import MigrationTest
from qemu_test import exec_command, wait_for_console_pattern


class THeadC9xx(MigrationTest):
    timeout = 15

    def probe_args(self, cpu, probe):
        self.set_machine('virt')
        self.require_accelerator('tcg')
        gcc = (os.getenv('QEMU_TEST_RISCV64_GCC') or
               shutil.which('riscv64-unknown-elf-gcc') or
               shutil.which('riscv64-linux-gnu-gcc'))
        if not gcc:
            self.skipTest('RISC-V cross compiler is unavailable')

        firmware = self.scratch_file('thead-c9xx.elf')
        subprocess.run([gcc, '-march=rv64imafdc_zicsr_zifencei', '-mabi=lp64d',
                        '-nostdlib', '-static', '-no-pie',
                        '-Wl,-n,-Ttext=0x80000000,--build-id=none',
                        f'-DTEST_{probe}', '-o', firmware,
                        self.data_file('riscv64', 'thead_c9xx.S')], check=True)
        return ('-accel', 'tcg', '-cpu', cpu, '-bios', 'none',
                '-device', f'loader,file={firmware},cpu-num=0')

    def run_probe(self, cpu, probe, *, reset=False):
        args = self.probe_args(cpu, probe)
        self.vm.set_console()
        self.vm.add_args(*args)
        self.vm.launch()
        wait_for_console_pattern(self, 'C9xx PASS', failure_message='C9xx FAIL')
        if reset:
            self.vm.cmd('system_reset')
            wait_for_console_pattern(self, 'C9xx PASS',
                                     failure_message='C9xx FAIL')

    def test_c906_memidx(self):
        self.run_probe('thead-c906', 'MEMIDX')

    def test_c907fd_memidx(self):
        self.run_probe('thead-c907fd', 'MEMIDX')

    def test_c906_fmemidx(self):
        self.run_probe('thead-c906', 'FMEMIDX')

    def test_c907fd_fmemidx(self):
        self.run_probe('thead-c907fd', 'FMEMIDX')

    def test_c906_mempair(self):
        self.run_probe('thead-c906', 'MEMPAIR')

    def test_c907fd_mempair(self):
        self.run_probe('thead-c907fd', 'MEMPAIR')

    def test_c906_zero_base(self):
        self.run_probe('thead-c906', 'ZERO_BASE')

    def test_c907fd_zero_base(self):
        self.run_probe('thead-c907fd', 'ZERO_BASE')

    def test_c906_ad(self):
        self.run_probe('thead-c906', 'AD')

    def test_c906_pmp(self):
        self.run_probe('thead-c906', 'PMP')

    def test_c906_satp(self):
        self.run_probe('thead-c906', 'SATP_C906')

    def test_rv64_satp(self):
        self.run_probe('rv64', 'SATP_RV64')

    def test_c906_maee(self):
        self.run_probe('thead-c906', 'MAEE')

    def test_c906_maee_io(self):
        self.run_probe('thead-c906', 'MAEE_IO')

    def test_c906_csr(self):
        self.run_probe('thead-c906', 'CSR_C906', reset=True)

    def test_c906_csr_rtl_reset(self):
        self.run_probe('thead-c906,x-thead-maee-reset=on', 'CSR_C906_RTL',
                       reset=True)

    def test_c906_xstatus_gates(self):
        self.run_probe('thead-c906', 'XSTATUS_GATES', reset=True)

    def test_c906_xstatus_migration(self):
        args = self.probe_args('thead-c906', 'XSTATUS_MIGRATION')
        uri = f'unix:{self.socket_dir().name}/migration.sock'
        dst = self.get_vm('c906-destination')
        dst.set_console()
        dst.add_args(*args, '-incoming', 'defer')
        dst.launch()
        self.vm.set_console()
        self.vm.add_args(*args)
        self.vm.launch()
        wait_for_console_pattern(self, 'C9xx READY')
        self.migrate_vms(uri, uri, dst, self.vm)
        exec_command(self, 'g', vm=dst)
        wait_for_console_pattern(self, 'C9xx PASS',
                                 failure_message='C9xx FAIL', vm=dst)

    def test_c907fd_csr(self):
        self.run_probe('thead-c907fd', 'CSR_C907FD', reset=True)

    def test_c907fd_sv48_pbmt(self):
        self.run_probe('thead-c907fd', 'SV48_PBMT')

    def test_c907fd_zbs(self):
        self.run_probe('thead-c907fd', 'ZBS')

    def test_c907fd_pmu(self):
        self.run_probe('thead-c907fd', 'PMU')

    def test_c907fd_fp(self):
        self.run_probe('thead-c907fd', 'FP')

    def test_c907fd_epmp(self):
        self.run_probe('thead-c907fd', 'EPMP', reset=True)

    def test_c907fd_zicbop(self):
        self.run_probe('thead-c907fd', 'ZICBOP')
        expansion = self.vm.cmd('query-cpu-model-expansion', type='full',
                                model={'name': 'thead-c907fd'})
        self.assertTrue(expansion['model']['props']['zicbop'])

    def test_rv64_alignment(self):
        self.run_probe('rv64,zicclsm=false', 'STD_ALIGNED')

    def test_rv64_zicclsm(self):
        self.run_probe('rv64,zicclsm=true', 'STD_UNALIGNED')


if __name__ == '__main__':
    THeadC9xx.main()
