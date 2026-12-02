# SPDX-License-Identifier: GPL-2.0-or-later

import os
import shutil
import struct
import subprocess
from pathlib import Path

from qemu_test import (QemuSystemTest, exec_command_and_wait_for_pattern,
                       wait_for_console_pattern)


class ArtInChipD13x(QemuSystemTest):
    timeout = 15

    def test_nand_boot_missing_image(self):
        self.set_machine('artinchip-d13x-demo88-nand')
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args('-accel', 'tcg', '-machine', 'boot-nand=on')
        self.vm.launch()
        wait_for_console_pattern(self,
                                 'Demo88 boot ROM: invalid NAND page table')

    def _build_firmware(self, boot_source=None):
        gcc = shutil.which('riscv64-unknown-elf-gcc')
        if not gcc:
            self.skipTest('RISC-V bare-metal toolchain is unavailable')

        source = self.data_file('riscv32', 'artinchip_d13x.S')
        firmware = self.scratch_file('demo88.elf')
        link_address = '0x40000100' if boot_source else '0x40000000'
        link_options = f'-Wl,-n,-Ttext={link_address},--build-id=none'
        defines = [f'-DBOOT_SOURCE={boot_source}'] if boot_source else []
        subprocess.run([gcc, '-march=rv32imafdc_zicsr', '-mabi=ilp32d',
                        '-nostdlib', link_options, *defines,
                        '-o', firmware, source], check=True)
        return firmware

    @staticmethod
    def _checksum(data):
        total = sum(word for (word,) in struct.iter_unpack('<I', data))
        return ~total & 0xffffffff

    def _spl_image(self, payload, *, pbp_program=b'', private_data=b''):
        header_size = 256
        load_address = 0x40000000
        payload += bytes(-len(payload) % 4)
        private_offset = header_size + len(payload)
        spl = bytearray(header_size) + payload + struct.pack('<I', 0x88)
        struct.pack_into('<4s8I', spl, 0, b'AIC ', 0, 0x10001, len(spl), 0,
                         len(payload), load_address,
                         load_address + header_size, 0)
        struct.pack_into('<II', spl, 0x40, private_offset, 4)
        struct.pack_into('<I', spl, 4, self._checksum(spl))

        pbp = bytearray(header_size)
        if pbp_program:
            struct.pack_into('<4I', pbp, 0x40,
                             header_size + len(pbp_program), len(private_data),
                             header_size, len(pbp_program))
            pbp += pbp_program + private_data
        struct.pack_into('<4sIII', pbp, 0, b'AIC ', 0, 0x10001, len(pbp))
        struct.pack_into('<I', pbp, 0x50, 2 * header_size)
        struct.pack_into('<I', pbp, 4, self._checksum(pbp))
        return pbp.ljust(2 * header_size, b'\x00') + spl

    def _nand_image(self, payload, table_page=0, corrupt_tail=False,
                    **resources):
        page_size = 2048
        image = self._spl_image(payload, **resources)
        self.assertLessEqual(len(image), page_size)

        table = bytearray(b'\xff' * page_size)
        struct.pack_into('<4sIHBBB', table, 0, b'AICP', 2, page_size,
                         64, 1, 1)
        struct.pack_into('<I', table, 20, table_page)
        struct.pack_into('<I', table, 36, 0)
        tail_checksum = self._checksum(image) ^ int(corrupt_tail)
        struct.pack_into('<IIIII', table, 40, table_page + 1, 0xffffffff,
                         0xffffffff, 0xffffffff, tail_checksum)
        struct.pack_into('<I', table, 36, self._checksum(table))

        spare = b'\xff' * 64
        nand = self.scratch_file('demo88-nand.raw')
        with open(nand, 'wb') as backend:
            if table_page:
                backend.seek(page_size)
                backend.write(b'\x00\xff')
                backend.seek(table_page * (page_size + len(spare)))
                spare = b'\xac' + spare[1:]
            backend.write(table + spare)
            backend.write(image.ljust(page_size + len(spare), b'\xff'))
            backend.truncate(65536 * (page_size + len(spare)))
        return nand

    def _launch_nand(self, nand, *, run_pbp=False):
        self.set_machine('artinchip-d13x-demo88-nand')
        self.require_accelerator('tcg')
        self.vm.set_console()
        options = 'boot-nand=on,run-pbp=on' if run_pbp else 'boot-nand=on'
        drive = f'if=none,id=nand,format=raw,snapshot=on,file={nand}'
        self.vm.add_args('-accel', 'tcg', '-machine', options,
                         '-audio', 'driver=none', '-nic', 'none',
                         '-drive', drive,
                         '-device', 'w25n01gv,bus=qspi0,drive=nand')
        self.vm.launch()

    def _spl_payload(self, boot_source):
        objcopy = shutil.which('riscv64-unknown-elf-objcopy')
        if not objcopy:
            self.skipTest('RISC-V bare-metal toolchain is unavailable')

        firmware = self._build_firmware(boot_source)
        binary = self.scratch_file('demo88-spl.bin')
        subprocess.run([objcopy, '-O', 'binary', firmware, binary], check=True)
        return Path(binary).read_bytes()

    def _boot_nand_fixture(self, table_page):
        payload = self._spl_payload(0x45)
        self._launch_nand(self._nand_image(payload, table_page))
        wait_for_console_pattern(self, 'Demo88 CLIC PASS',
                                 failure_message='Demo88 CLIC FAIL')

    def test_nand_boot_reset(self):
        self._boot_nand_fixture(table_page=0)
        self.vm.cmd('system_reset')
        wait_for_console_pattern(self, 'Demo88 CLIC PASS',
                                 failure_message='Demo88 CLIC FAIL')

    def test_nand_boot_bad_first_block(self):
        self._boot_nand_fixture(table_page=64)

    def test_nand_boot_bad_tail(self):
        self._launch_nand(self._nand_image(bytes(4), corrupt_tail=True))
        wait_for_console_pattern(self,
                                 'Demo88 boot ROM: invalid NAND image tail')

    def _launch_nor(self, image, *, run_pbp=False):
        backend = self.scratch_file('demo88-nor.raw')
        with open(backend, 'wb') as flash:
            flash.write(image)
            flash.truncate(16 * 1024 * 1024)
        self._launch_nor_backend(backend, run_pbp=run_pbp)

    def _launch_nor_backend(self, backend, *args, run_pbp=False):
        self.set_machine('artinchip-d13x-d133cbv-nor')
        self.require_accelerator('tcg')
        self.vm.set_console()
        drive = f'if=none,id=nor,format=raw,snapshot=on,file={backend}'
        options = 'boot-nor=on,run-pbp=on' if run_pbp else 'boot-nor=on'
        self.vm.add_args('-accel', 'tcg', '-machine', options,
                         '-audio', 'driver=none', '-nic', 'none',
                         '-drive', drive,
                         '-device', 'w25q128,bus=qspi0,drive=nor', *args)
        self.vm.launch()

    def test_nor_xip_execution(self):
        gcc = shutil.which('riscv64-unknown-elf-gcc')
        objcopy = shutil.which('riscv64-unknown-elf-objcopy')
        if not gcc or not objcopy:
            self.skipTest('RISC-V bare-metal toolchain is unavailable')

        source = self.data_file('riscv32', 'artinchip_d13x_xip.S')
        firmware = self.scratch_file('xip.elf')
        binary = self.scratch_file('xip.bin')
        subprocess.run([gcc, '-march=rv32imafdc', '-mabi=ilp32d', '-nostdlib',
                        '-Wl,-n,-Ttext=0x30000000,--build-id=none',
                        '-o', firmware, source], check=True)
        subprocess.run([objcopy, '-O', 'binary', firmware, binary], check=True)

        entry_offset = 0x1000
        fixture = Path(binary).read_bytes()
        boot = Path(self.scratch_file('xip-rom.bin'))
        boot.write_bytes(fixture[:entry_offset])
        backend = self.scratch_file('xip-nor.raw')
        with open(backend, 'wb') as flash:
            flash.seek(entry_offset)
            flash.write(fixture[entry_offset:])
            flash.truncate(16 * 1024 * 1024)

        self.set_machine('artinchip-d13x-d133cbv-nor')
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args('-accel', 'tcg', '-bios', str(boot),
                         '-drive', f'if=none,id=nor,format=raw,file={backend}',
                         '-device', 'w25q128,bus=qspi0,drive=nor')
        self.vm.launch()
        wait_for_console_pattern(self, 'XIP')

    def test_nor_boot_reset(self):
        self._launch_nor(self._spl_image(self._spl_payload(0x44)))
        wait_for_console_pattern(self, 'Demo88 CLIC PASS',
                                 failure_message='Demo88 CLIC FAIL')
        self.vm.cmd('system_reset')
        wait_for_console_pattern(self, 'Demo88 CLIC PASS',
                                 failure_message='Demo88 CLIC FAIL')

    def test_nor_boot_bad_spl(self):
        image = self._spl_image(bytes(4))
        self._launch_nor(image[:-1] + b'\xff')
        wait_for_console_pattern(self, 'Demo88 boot ROM: invalid SPL image')

    def test_nand_boot_missing_pbp(self):
        self._launch_nand(self._nand_image(bytes(4)), run_pbp=True)
        wait_for_console_pattern(self, 'Demo88 boot ROM: invalid PBP resources',
                                 failure_message='Demo88 boot ROM: SPI NAND SPL')

    def test_nor_boot_missing_pbp(self):
        self._launch_nor(self._spl_image(bytes(4)), run_pbp=True)
        wait_for_console_pattern(self, 'Demo88 boot ROM: invalid PBP resources',
                                 failure_message='Demo88 boot ROM: SPI NOR SPL')

    def _returning_pbp(self):
        riscv_ret = 0x00008067
        program = bytearray(struct.pack('<4sII', b'PBP ', 0, riscv_ret))
        struct.pack_into('<I', program, 4, self._checksum(program))
        return program

    def test_nor_boot_bad_pbp_private_data(self):
        private_data = struct.pack('<II', 0x41490006, 12) + bytes(4)
        image = self._spl_image(bytes(4), pbp_program=self._returning_pbp(),
                                private_data=private_data)
        self._launch_nor(image, run_pbp=True)
        wait_for_console_pattern(self, 'Demo88 boot ROM: invalid PBP resources',
                                 failure_message='Demo88 boot ROM: SPI NOR PBP')

    def test_nor_boot_bad_pbp_checksum(self):
        program = self._returning_pbp()
        program[4] ^= 1
        private_data = struct.pack('<II', 0x4149ffff, 0)
        image = self._spl_image(bytes(4), pbp_program=program,
                                private_data=private_data)
        self._launch_nor(image, run_pbp=True)
        wait_for_console_pattern(self, 'Demo88 boot ROM: invalid PBP resources',
                                 failure_message='Demo88 boot ROM: SPI NOR PBP')

    def test_nand_boot_pbp_without_psram(self):
        private_data = struct.pack('<II', 0x4149ffff, 0)
        nand = self._nand_image(bytes(4), pbp_program=self._returning_pbp(),
                                private_data=private_data)
        self._launch_nand(nand, run_pbp=True)
        wait_for_console_pattern(self, 'Demo88 boot ROM: SPI NAND PBP')
        wait_for_console_pattern(self, 'Demo88 boot ROM: PSRAM XIP is disabled',
                                 failure_message='Demo88 boot ROM: SPI NAND SPL')

    def _check_vendor_pbp_reset(self, medium, board_marker):
        for attempt in range(3):
            if attempt:
                self.vm.cmd('system_reset')
            wait_for_console_pattern(self, f'Demo88 boot ROM: SPI {medium} PBP')
            wait_for_console_pattern(self, 'Pre-Boot Program')
            wait_for_console_pattern(self, 'Psram_init done.',
                                     failure_message='Psram_init failed')
            wait_for_console_pattern(self, 'tinySPL (full)',
                                     failure_message='Demo88 boot ROM: PBP returned')
            for marker in ('FDT CRC32 verify OK.',
                           'Welcome to ArtInChip Luban-Lite',
                           board_marker, 'aic />'):
                wait_for_console_pattern(self, marker)
            exec_command_and_wait_for_pattern(
                self, 'version', 'Welcome to ArtInChip Luban-Lite')
            wait_for_console_pattern(self, 'aic />')

    def test_vendor_nor_pbp_reset(self):
        image = os.environ.get('QEMU_TEST_D133CBV_NOR')
        if not image:
            self.skipTest('Set QEMU_TEST_D133CBV_NOR to a stock D133CBV NOR image')
        self._launch_nor_backend(image, run_pbp=True)
        self._check_vendor_pbp_reset('NOR', 'Board: demo88-nor')

    def test_vendor_nand_pbp_reset(self):
        image = os.environ.get('QEMU_TEST_D133CBV_NAND')
        if not image:
            self.skipTest('Set QEMU_TEST_D133CBV_NAND to a stock D13x NAND image')
        self._launch_nand(image, run_pbp=True)
        self._check_vendor_pbp_reset('NAND', 'Boot device = 5(BD_SPINAND)')

    def _check_vendor_nor_shell(self, watchdog=False):
        markers = ['Demo88 boot ROM: SPI NOR SPL', 'tinySPL (full)',
                   'FDT CRC32 verify OK.', 'Board: demo88-nor']
        if watchdog:
            markers.append('Reset action: Watchdog-Reset, reason: Command-Reboot')
        for marker in [*markers, 'aic />']:
            wait_for_console_pattern(self, marker)
        exec_command_and_wait_for_pattern(self, 'cat /data/readme.txt',
                                          'This is a file that stored in /data')

    def test_vendor_nor_reset(self):
        image = os.environ.get('QEMU_TEST_D133CBV_NOR')
        if not image:
            self.skipTest('Set QEMU_TEST_D133CBV_NOR to a stock D133CBV NOR image')
        self._launch_nor_backend(image, '-global',
                                 'artinchip-psadc-v10.sample-code=1335')
        self._check_vendor_nor_shell()
        exec_command_and_wait_for_pattern(self, 'test_dma_memcpy 4096',
                                          'DMA test succeed!')
        output = exec_command_and_wait_for_pattern(
            self, 'test_dma_memset 423254908 4099', 'DMA test succeed!',
            failure_message='DMA test fail!')
        self.assertIn(b'val 0x193a5b7c', output)
        exec_command_and_wait_for_pattern(self, 'test_psadc -n 1',
                                          'Ch0_ADC', failure_message='timeout')
        sample = wait_for_console_pattern(self, 'aic />',
                                          failure_message='Read timeout!')
        self.assertIn(b'1335', sample.split())
        self.vm.cmd('qom-set', path='/machine/soc/psadc',
                    property='channel6-sample-code', value=1973)
        exec_command_and_wait_for_pattern(self, 'test_psadc -n 1',
                                          'Ch0_ADC', failure_message='timeout')
        sample = wait_for_console_pattern(self, 'aic />',
                                          failure_message='Read timeout!')
        self.assertIn(b'1973', sample.split())
        self.vm.cmd('system_reset')
        self._check_vendor_nor_shell()
        exec_command_and_wait_for_pattern(self, 'reboot', 'Restarting system')
        self._check_vendor_nor_shell(watchdog=True)

    def test_nested_interrupts(self):
        self.set_machine('artinchip-d13x-demo88-nand')
        self.require_accelerator('tcg')
        firmware = self._build_firmware()
        self.vm.set_console()
        self.vm.add_args('-accel', 'tcg', '-device',
                         f'loader,file={firmware},cpu-num=0')
        self.vm.launch()
        wait_for_console_pattern(self, 'Demo88 CLIC PASS',
                                 failure_message='Demo88 CLIC FAIL')


if __name__ == '__main__':
    QemuSystemTest.main()
