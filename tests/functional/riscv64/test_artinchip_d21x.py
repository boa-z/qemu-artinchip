# SPDX-License-Identifier: GPL-2.0-or-later

import os
import shutil
import struct
import subprocess
from pathlib import Path

from qemu_test import (QemuSystemTest, exec_command_and_wait_for_pattern,
                       interrupt_interactive_console_until_pattern,
                       wait_for_console_pattern)


def build_guest_rom(test, profile):
    tools = ('make', 'riscv64-unknown-elf-gcc', 'riscv64-unknown-elf-objcopy')
    if not all(shutil.which(tool) for tool in tools):
        test.skipTest('RISC-V bare-metal ROM build tools are unavailable')
    directory = Path(test.data_file()).parents[1] / 'roms' / 'artinchip'
    binary = Path(test.scratch_file(f'artinchip-d21x-{profile}-rom.bin'))
    subprocess.run(['make', '-s', '-C', directory, f'BUILD_DIR={binary.parent}',
                    'CROSS_COMPILE=riscv64-unknown-elf-', binary], check=True)
    return str(binary)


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

    def _nand_image(self, payload, *, pbp=None, loader_offset=None):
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
            program.extend(bytes(-len(program) % 4))
            struct.pack_into('<4sII', program, 0, b'PBP ', 0, 0x10001)
            struct.pack_into('<I', program, 4, self._checksum(program))
            struct.pack_into('<II', outer, 0x48, len(outer), len(program))
            outer.extend(program)
            struct.pack_into('<II', outer, 0x40, len(outer), 4)
            outer.extend(struct.pack('<I', 0x213))

        spl_offset = (len(outer) + 511) & ~511
        struct.pack_into('<4sIII', outer, 0, b'AIC ', 0, 0x10001, len(outer))
        struct.pack_into('<I', outer, 0x50,
                         spl_offset if loader_offset is None else loader_offset)
        struct.pack_into('<I', outer, 4, self._checksum(outer))
        wrapped = outer.ljust(spl_offset, b'\x00') + spl

        pages = [wrapped[offset:offset + page_size]
                 for offset in range(0, len(wrapped), page_size)]
        table = bytearray(b'\xff' * page_size)
        struct.pack_into('<4sIH', table, 0, b'AICP', len(pages) + 1, page_size)
        struct.pack_into('<I', table, 20, 0)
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
        self._nand_reset(False)

    def test_guest_rom_reset(self):
        self._nand_reset(True)

    def _nand_reset(self, guest_rom):
        self._set_nand_boot()
        if guest_rom:
            self.vm.add_args('-bios', build_guest_rom(self, 'nand'))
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
        self._pbp_verify_magic(False)

    def test_guest_rom_pbp_verify_magic(self):
        self._pbp_verify_magic(True)

    def _pbp_verify_magic(self, guest_rom):
        self._set_nand_boot()
        gcc = shutil.which('riscv64-unknown-elf-gcc')
        objcopy = shutil.which('riscv64-unknown-elf-objcopy')
        if not gcc or not objcopy:
            self.skipTest('RISC-V bare-metal toolchain is unavailable')

        source = self.data_file('riscv64', 'artinchip_d21x.S')
        firmware = self.scratch_file('d213-pbp.elf')
        binary = self.scratch_file('d213-pbp.bin')
        callbacks = ['-DPBP_GUEST_CALLBACKS'] if guest_rom else []
        subprocess.run([gcc, '-march=rv64gc', '-mabi=lp64d', '-nostdlib',
                        '-DPBP_VERIFY_MAGIC', *callbacks,
                        '-Wl,-n,-Ttext=0x103120,--build-id=none',
                        '-o', firmware, source], check=True)
        subprocess.run([objcopy, '-O', 'binary', firmware, binary], check=True)
        nand = self._nand_image(b'', pbp=Path(binary).read_bytes())

        self.vm.set_console()
        if guest_rom:
            self.vm.add_args('-bios', build_guest_rom(self, 'nand-pbp'))
        else:
            self.vm.add_args('-machine', 'boot-pbp=on')
        self.vm.add_args('-drive', f'if=none,id=nand,format=raw,file={nand}',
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

        self._expect_host_rom_bad_table(nand)

    def _expect_host_rom_bad_table(self, nand):
        self.vm.add_args('-drive', f'if=none,id=nand,format=raw,file={nand}',
                         '-device', 'w25n01gv,bus=qspi0,drive=nand', '-S')
        self.vm.launch()
        self.vm.shutdown()
        self.assertIn('D213 boot ROM: invalid AICP NAND page table',
                      self.vm.get_log())

    def _misaddressed_table(self):
        self._set_nand_boot()
        nand = self._nand_image(bytes(32))
        with open(nand, 'r+b') as image:
            table = bytearray(image.read(2048))
            struct.pack_into('<I', table, 20, 64)
            struct.pack_into('<I', table, 36, 0)
            struct.pack_into('<I', table, 36, self._checksum(table))
            image.seek(0)
            image.write(table)
        return nand

    def test_nand_table_row(self):
        self._expect_host_rom_bad_table(self._misaddressed_table())

    def test_guest_rom_table_row(self):
        self._expect_guest_rom_media_error(self._misaddressed_table(), 'nand')

    def test_guest_rom_bad_block(self):
        self._guest_rom_invalid_media(True)

    def test_guest_rom_bad_page_checksum(self):
        self._guest_rom_invalid_media(False)

    def test_guest_rom_pbp_short_inner_header(self):
        self._guest_rom_invalid_loader_offset(2048 - 4)

    def test_guest_rom_pbp_offset_outside_sram(self):
        self._guest_rom_invalid_loader_offset(0x15000)

    def _guest_rom_invalid_loader_offset(self, offset):
        self._set_nand_boot()
        nand = self._nand_image(bytes(1276), pbp=bytes(32),
                                loader_offset=offset)
        self._expect_guest_rom_media_error(nand, 'nand-pbp')

    def _guest_rom_invalid_media(self, bad_block):
        self._set_nand_boot()
        nand = self._nand_image(bytes(32))
        with open(nand, 'r+b') as image:
            if bad_block:
                image.seek(2048)
                image.write(b'\x00')
            else:
                table = bytearray(image.read(2048))
                table[56] ^= 1
                struct.pack_into('<I', table, 36, 0)
                struct.pack_into('<I', table, 36, self._checksum(table))
                image.seek(0)
                image.write(table)
        self._expect_guest_rom_media_error(nand, 'nand')

    def _expect_guest_rom_media_error(self, nand, profile):
        self.vm.set_console()
        self.vm.add_args('-bios', build_guest_rom(self, profile),
                         '-drive', f'if=none,id=nand,format=raw,file={nand}',
                         '-device', 'w25n01gv,bus=qspi0,drive=nand')
        self.vm.launch()
        wait_for_console_pattern(self, 'D21x boot ROM: invalid NAND boot image',
                                 failure_message='D21x boot ROM trap:')


class ArtInChipD213StockNAND(QemuSystemTest):
    def _boot_stock(self, image_var, markers, failure_message=None, pbp=False,
                    guest_rom=None):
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
        if guest_rom:
            self.vm.add_args('-bios', build_guest_rom(self, guest_rom))
        self.vm.launch()
        for marker in markers:
            wait_for_console_pattern(self, marker,
                                     failure_message=failure_message)

    def test_stock_linux_pbp_entry(self):
        self._boot_stock('QEMU_TEST_D213_LINUX_NAND',
                         ('Pre-Boot Program ...', 'SPINAND', 'DDR3 128MB'),
                         failure_message='Enter upgrade mode by hardware PIN',
                         pbp=True)

    def test_guest_rom_linux_shell(self):
        self._boot_stock('QEMU_TEST_D213_LINUX_NAND',
                         ('D21x boot ROM: SPI NAND SPL', 'U-Boot SPL',
                          'Welcome to ArtInChip Luban Linux', '[aic@] #'),
                         failure_message='Kernel panic', guest_rom='nand')

    def test_guest_rom_rtthread_shell(self):
        self._boot_stock('QEMU_TEST_D213_RTTHREAD_NAND',
                         ('D21x boot ROM: SPI NAND SPL', 'tinySPL (full)',
                          'FDT CRC32 verify OK.',
                          'Welcome to ArtInChip Luban-Lite'),
                         guest_rom='nand')
        interrupt_interactive_console_until_pattern(self, 'aic />')
        self._check_shell_output('ls /rodata', 'lvgl_data')

    def _check_shell_output(self, command, expected):
        console = self.vm.console_socket
        timeout = console.gettimeout()
        try:
            console.settimeout(5)
            for _ in range(3):
                try:
                    exec_command_and_wait_for_pattern(self, command, expected)
                    return
                except TimeoutError:
                    continue
            self.fail(f'{command!r} did not produce {expected!r}')
        finally:
            console.settimeout(timeout)

    def test_guest_rom_linux_pbp_entry(self):
        self._guest_rom_pbp_entry('QEMU_TEST_D213_LINUX_NAND')

    def test_guest_rom_rtthread_pbp_entry(self):
        self._guest_rom_pbp_entry('QEMU_TEST_D213_RTTHREAD_NAND')

    def _guest_rom_pbp_entry(self, image_var):
        self._boot_stock(image_var,
                         ('D21x boot ROM: SPI NAND PBP', 'Pre-Boot Program',
                          'SPINAND', 'unresolved PBP clock query at 0x5ea'),
                         guest_rom='nand-pbp')

    def test_stock_rtthread_pbp_entry(self):
        self._boot_stock('QEMU_TEST_D213_RTTHREAD_NAND',
                         ('Pre-Boot Program ...', 'SPINAND', 'DDR3 128MB'),
                         failure_message='Enter upgrade mode by hardware PIN',
                         pbp=True)

    def test_stock_rtthread_nand(self):
        self._boot_stock('QEMU_TEST_D213_RTTHREAD_NAND',
                         ('tinySPL (full)', 'FDT CRC32 verify OK.',
                          'Welcome to ArtInChip Luban-Lite'))
        interrupt_interactive_console_until_pattern(self, 'aic />')
        self._check_shell_output('ls /rodata', 'lvgl_data')
        wait_for_console_pattern(self, 'aic />')
        exec_command_and_wait_for_pattern(
            self, 'echo qemu-d213-nand /data/qemu-check.txt', 'aic />')
        self._check_shell_output('cat /data/qemu-check.txt', 'qemu-d213-nand')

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
