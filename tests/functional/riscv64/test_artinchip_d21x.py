# SPDX-License-Identifier: GPL-2.0-or-later

import os
import shutil
import struct
import subprocess
from pathlib import Path

from qemu_test import (QemuSystemTest, exec_command_and_wait_for_pattern,
                       wait_for_console_pattern)


class ArtInChipD213(QemuSystemTest):
    timeout = 15

    def _set_nand_boot(self):
        self.set_machine('artinchip-d21x-d213ecv-demo')
        self.require_accelerator('tcg')
        self.vm.set_machine('artinchip-d21x-d213ecv-demo,boot-nand=on')
        self.vm.add_args('-accel', 'tcg')

    def _boot(self, raw):
        self.set_machine('artinchip-d21x-d213ecv-demo')
        self.require_accelerator('tcg')
        gcc = shutil.which('riscv64-unknown-elf-gcc')
        objcopy = shutil.which('riscv64-unknown-elf-objcopy')
        if not gcc or (raw and not objcopy):
            self.skipTest('RISC-V bare-metal toolchain is unavailable')

        source = self.data_file('riscv64', 'artinchip_d21x.S')
        firmware = self.scratch_file('d213.elf')
        subprocess.run([gcc, '-march=rv64gc', '-mabi=lp64d', '-nostdlib',
                        '-Wl,-n,-Ttext=0x40000000,--build-id=none',
                        '-o', firmware, source], check=True)
        if raw:
            binary = self.scratch_file('d213.bin')
            subprocess.run([objcopy, '-O', 'binary', firmware, binary],
                           check=True)
            firmware = binary

        self.vm.set_console()
        self.vm.add_args('-accel', 'tcg', '-kernel', firmware)
        self.vm.launch()
        wait_for_console_pattern(self, 'D213 bare-metal PASS',
                                 failure_message='D213 bare-metal FAIL')

    def test_elf(self):
        self._boot(raw=False)

    def test_raw(self):
        self._boot(raw=True)

    @staticmethod
    def _checksum(data):
        padding = b'\x00' * (-len(data) % 4)
        words = struct.iter_unpack('<I', data + padding)
        return ~sum(word for (word,) in words) & 0xffffffff

    def _nand_image(self, payload, *, pbp=None):
        page_size = 2048
        oob = b'\xff' * 64
        load = 0x42000000
        spl = bytearray(256) + payload + struct.pack('<I', 0x213)
        struct.pack_into('<4s8I', spl, 0, b'AIC ', 0, 0x10001, len(spl), 0,
                         len(payload), load, load + 256, 0)
        struct.pack_into('<II', spl, 0x40, 256 + len(payload), 4)
        struct.pack_into('<I', spl, 4, self._checksum(spl))

        outer = bytearray(256)
        if pbp is not None:
            program = bytearray(32) + pbp
            struct.pack_into('<4sII', program, 0, b'PBP ', 0, 0x10001)
            struct.pack_into('<I', program, 4, self._checksum(program))
            struct.pack_into('<II', outer, 0x48, len(outer), len(program))
            outer.extend(program)

        spl_offset = (len(outer) + 511) & ~511
        struct.pack_into('<4sIII', outer, 0, b'AIC ', 0, 0x10001, len(outer))
        struct.pack_into('<I', outer, 0x50, spl_offset)
        struct.pack_into('<I', outer, 4, self._checksum(outer))
        wrapped = outer.ljust(spl_offset, b'\x00') + spl

        pages = [wrapped[offset:offset + page_size]
                 for offset in range(0, len(wrapped), page_size)]
        table = bytearray(b'\xff' * page_size)
        struct.pack_into('<4sIH', table, 0, b'AICP', len(pages) + 1, page_size)
        struct.pack_into('<I', table, 36, 0)
        for index, page in enumerate(pages, 1):
            struct.pack_into('<IIIII', table, 20 + 20 * index, index,
                             0xffffffff, 0xffffffff, 0xffffffff,
                             self._checksum(page))
        struct.pack_into('<I', table, 36, self._checksum(table))

        nand = self.scratch_file('d213-nand.raw')
        with open(nand, 'wb') as image:
            image.write(table + oob)
            for page in pages:
                image.write(page.ljust(page_size, b'\xff') + oob)
            image.truncate(65536 * (page_size + len(oob)))
        return nand

    def test_nand_reset(self):
        self._set_nand_boot()
        gcc = shutil.which('riscv64-unknown-elf-gcc')
        objcopy = shutil.which('riscv64-unknown-elf-objcopy')
        if not gcc or not objcopy:
            self.skipTest('RISC-V bare-metal toolchain is unavailable')

        source = self.data_file('riscv64', 'artinchip_d21x.S')
        firmware = self.scratch_file('d213-spl.elf')
        binary = self.scratch_file('d213-spl.bin')
        subprocess.run([gcc, '-march=rv64gc', '-mabi=lp64d', '-nostdlib',
                        '-DNAND_BOOT',
                        '-Wl,-n,-Ttext=0x42000100,--build-id=none',
                        '-o', firmware, source], check=True)
        subprocess.run([objcopy, '-O', 'binary', firmware, binary], check=True)
        nand = self._nand_image(Path(binary).read_bytes())

        self.vm.set_console()
        self.vm.add_args('-drive', f'if=none,id=nand,format=raw,file={nand}',
                         '-device', 'w25n01gv,bus=qspi0,drive=nand')
        self.vm.launch()
        wait_for_console_pattern(self, 'D213 bare-metal PASS',
                                 failure_message='D213 bare-metal FAIL')
        self.vm.cmd('system_reset')
        wait_for_console_pattern(self, 'D213 bare-metal PASS',
                                 failure_message='D213 bare-metal FAIL')

    def test_pbp_verify_magic(self):
        self._set_nand_boot()
        gcc = shutil.which('riscv64-unknown-elf-gcc')
        objcopy = shutil.which('riscv64-unknown-elf-objcopy')
        if not gcc or not objcopy:
            self.skipTest('RISC-V bare-metal toolchain is unavailable')

        source = self.data_file('riscv64', 'artinchip_d21x.S')
        firmware = self.scratch_file('d213-pbp.elf')
        binary = self.scratch_file('d213-pbp.bin')
        subprocess.run([gcc, '-march=rv64gc', '-mabi=lp64d', '-nostdlib',
                        '-DPBP_VERIFY_MAGIC',
                        '-Wl,-n,-Ttext=0x103120,--build-id=none',
                        '-o', firmware, source], check=True)
        subprocess.run([objcopy, '-O', 'binary', firmware, binary], check=True)
        nand = self._nand_image(b'', pbp=Path(binary).read_bytes())

        self.vm.set_console()
        self.vm.add_args('-machine', 'boot-pbp=on',
                         '-drive', f'if=none,id=nand,format=raw,file={nand}',
                         '-device', 'w25n01gv,bus=qspi0,drive=nand')
        self.vm.launch()
        wait_for_console_pattern(self, 'D213 PBP verify magic PASS',
                                 failure_message='D213 PBP verify magic FAIL')

    def test_nand_bad_table(self):
        self._set_nand_boot()
        nand = self._nand_image(bytes(32))
        with open(nand, 'r+b') as image:
            image.seek(36)
            checksum = image.read(1)[0]
            image.seek(36)
            image.write(bytes([checksum ^ 1]))

        self.vm.add_args('-drive', f'if=none,id=nand,format=raw,file={nand}',
                         '-device', 'w25n01gv,bus=qspi0,drive=nand', '-S')
        self.vm.launch()
        self.vm.shutdown()
        self.assertIn('D213 boot ROM: invalid AICP NAND page table',
                      self.vm.get_log())


class ArtInChipD213StockNAND(QemuSystemTest):
    def _boot_stock(self, image_var, markers, failure_message=None, pbp=False):
        image = os.environ.get(image_var)
        if not image:
            self.skipTest(f'Set {image_var} to a stock D213 NAND backing file')
        image = str(Path(image).resolve()).replace(',', ',,')
        self.set_machine('artinchip-d21x-d213ecv-demo')
        self.require_accelerator('tcg')
        self.vm.set_console()
        drive = f'if=none,id=nand,format=raw,snapshot=on,file={image}'
        self.vm.add_args('-accel', 'tcg', '-machine', 'boot-nand=on',
                         '-audio', 'driver=none', '-nic', 'none',
                         '-drive', drive,
                         '-device', 'w25n01gv,bus=qspi0,drive=nand')
        if pbp:
            self.vm.add_args('-machine', 'boot-pbp=on')
        self.vm.launch()
        for marker in markers:
            wait_for_console_pattern(self, marker,
                                     failure_message=failure_message)

    def test_stock_linux_pbp_entry(self):
        self._boot_stock('QEMU_TEST_D213_LINUX_NAND',
                         ('Pre-Boot Program ...', 'SPINAND', 'DDR3 128MB'),
                         failure_message='Enter upgrade mode by hardware PIN',
                         pbp=True)

    def test_stock_rtthread_pbp_entry(self):
        self._boot_stock('QEMU_TEST_D213_RTTHREAD_NAND',
                         ('Pre-Boot Program ...', 'SPINAND', 'DDR3 128MB'),
                         failure_message='Enter upgrade mode by hardware PIN',
                         pbp=True)

    def test_stock_rtthread_nand(self):
        self._boot_stock('QEMU_TEST_D213_RTTHREAD_NAND',
                         ('tinySPL (full)', 'FDT CRC32 verify OK.',
                          'Welcome to ArtInChip Luban-Lite', 'aic />'))
        output = exec_command_and_wait_for_pattern(self, 'ls /rodata', 'aic />')
        self.assertIn(b'lvgl_data', output)
        exec_command_and_wait_for_pattern(
            self, 'echo qemu-d213-nand /data/qemu-check.txt', 'aic />')
        output = exec_command_and_wait_for_pattern(
            self, 'cat /data/qemu-check.txt', 'aic />')
        self.assertIn(b'qemu-d213-nand', output)

    def test_stock_linux_nand(self):
        self._boot_stock('QEMU_TEST_D213_LINUX_NAND',
                         ('U-Boot SPL', 'Jumping to U-Boot via RISC-V OpenSBI',
                          'Starting kernel', 'Welcome to ArtInChip Luban Linux',
                          '[aic@] #'), failure_message='Kernel panic')
        output = exec_command_and_wait_for_pattern(
            self, 'cat /proc/mounts', '[aic@] #',
            failure_message='Kernel panic')
        self.assertIn(b'ubi0:rootfs / ubifs rw,', output)


if __name__ == '__main__':
    QemuSystemTest.main()
