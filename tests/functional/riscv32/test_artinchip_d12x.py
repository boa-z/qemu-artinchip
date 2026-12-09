import os
from pathlib import Path
import shutil
import struct
import subprocess
import time

from qemu_test import QemuSystemTest
from qemu_test import exec_command_and_wait_for_pattern
from qemu_test import wait_for_console_pattern


class ArtInChipDemo68(QemuSystemTest):
    def _launch_sdk_hal(self, device, *args, defines=''):
        sdk = os.getenv('QEMU_TEST_LUBAN_LITE')
        if not sdk:
            self.skipTest('Set QEMU_TEST_LUBAN_LITE to the Luban-Lite SDK')
        sdk = Path(sdk).resolve()
        compiler = sdk / 'toolchain/bin/riscv64-unknown-elf-gcc'
        work = Path(self.scratch_file('rtconfig.h')).parent
        (work / 'rtconfig.h').write_text(
            '#define KERNEL_BAREMETAL\n#define PLATFORM_LUBANLITE\n'
            '#define CPU_BASE 0x20000000\n#define CACHE_LINE_SIZE 32\n'
            '#define AIC_LOG_LEVEL 0\n' + defines, encoding='ascii')
        entry = work / 'start.S'
        entry.write_text('.text\n.globl _start\n_start:\n'
                         'li sp, 0x30048000\ncall run_probe\n1: j 1b\n',
                         encoding='ascii')
        firmware = work / f'{device}.elf'
        probe = self.data_file('riscv32', f'artinchip_d12x_{device}.c')
        hal = {'cir': 'hal_cir.c', 'spienc': 'hal_spienc_v1x.c'}[device]
        includes = [work, sdk / 'bsp/common/include',
                    sdk / 'bsp/artinchip/sys/d12x/include',
                    sdk / 'bsp/artinchip/include/hal',
                    sdk / 'bsp/artinchip/include/drv_bare',
                    sdk / 'kernel/common/include/osal']
        subprocess.run([compiler, '-march=rv32imac', '-mabi=ilp32', '-Os',
                        '-nostdlib', '-fno-builtin', '-msmall-data-limit=0',
                        '-ffunction-sections', '-Wl,--gc-sections,--no-relax',
                        '-Wl,-Ttext=0x30040000', *(f'-I{p}' for p in includes),
                        entry, probe,
                        sdk / 'bsp/artinchip/hal' / device / hal,
                        '-o', firmware], check=True)
        self.set_machine('artinchip-d12x-demo68-nor')
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args('-bios', 'none', '-device',
                         f'loader,file={firmware},cpu-num=0', *args)
        self.vm.launch()

    def test_sdk_cir_hal(self):
        self._launch_sdk_hal('cir')
        wait_for_console_pattern(self, 'CIR HAL NEC and RC5 timing passed',
                                 failure_message='CIR HAL mismatch')

    def test_sdk_spienc_hal(self):
        nor = Path(self.scratch_file('spienc.raw'))
        with nor.open('wb') as image:
            image.truncate(16 * 1024 * 1024)
            image.seek(0x1203)
            image.write(bytes.fromhex(
                'ec3bd6c62b331249e46b857bdaab6eeebf8e667562f60d8e'
                '1f6b7df5895087a520ecc0d193'))
        self._launch_sdk_hal(
            'spienc', '-machine', 'spienc-key-secret=spikey',
            '-object', 'secret,id=spikey,format=base64,'
            'data=AAECAwQFBgcICQoLDA0ODxAREhMUFRYX',
            '-drive', f'if=none,format=raw,id=nor,file={nor}',
            '-device', 'zb25vq128a,bus=qspi0,drive=nor',
            defines='#define AIC_SPIENC_QSPI0\n'
                    '#define AIC_SPIENC_QSPI0_TWEAK 0x12345678\n')
        wait_for_console_pattern(self, 'SPI ENC HAL PIO and XIP passed',
                                 failure_message='SPI ENC HAL mismatch')

    def _setup_nor(self, console, run_pbp=False):
        self.set_machine('artinchip-d12x-demo68-nor')
        self.require_accelerator('tcg')
        self.vm.add_args('-machine', 'boot-nor=on')
        if run_pbp:
            self.vm.add_args('-machine', 'run-pbp=on')
        self.vm.set_console(console_index=console)

    def test_erased_nor(self):
        self._setup_nor(0)
        self.vm.add_args('-device', 'zb25vq128a,bus=qspi0')
        self.vm.launch()
        wait_for_console_pattern(self, 'Demo68 boot ROM: invalid PBP header')

    def test_erased_nor_pbp(self):
        self._setup_nor(0, run_pbp=True)
        self.vm.add_args('-device', 'zb25vq128a,bus=qspi0')
        self.vm.launch()
        for marker in ('invalid PBP header', 'trying backup NOR PBP',
                       'invalid PBP header'):
            wait_for_console_pattern(self, f'Demo68 boot ROM: {marker}',
                                     'Demo68 boot ROM: SPI NOR PBP')

    def _wait_for_shell(self):
        output = b''
        for marker in ('tinySPL (full)', 'FDT CRC32 verify OK.',
                       'Board: demo68-nor', 'Flash ID: 0x5e4018',
                       'Find a ZBIT flash chip. Size is 16777216 bytes.',
                       'aic />'):
            output += wait_for_console_pattern(self, marker, 'CPU Exception')
        return output

    def _check_display(self):
        frame = Path(self.scratch_file('demo68.ppm'))
        header = b'P6\n480 272\n255\n'
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            self.vm.cmd('screendump', filename=str(frame))
            image = frame.read_bytes()
            if (image.startswith(header) and
                    len(image) == len(header) + 480 * 272 * 3 and
                    len(set(image[len(header):])) > 8):
                return
            time.sleep(0.1)
        self.fail('Demo68 did not render a non-uniform 480x272 framebuffer')

    def _add_sdk_nor(self, console=1, run_pbp=False):
        image = os.getenv('QEMU_TEST_D12X_NOR')
        if not image:
            self.skipTest('Set QEMU_TEST_D12X_NOR to the SDK NOR burner image')
        nor = self.scratch_file('demo68-nor.raw')
        shutil.copyfile(image, nor)
        self._setup_nor(console, run_pbp=run_pbp)
        self.vm.add_args('-drive', f'if=none,format=raw,id=nor,file={nor}',
                         '-device', 'zb25vq128a,bus=qspi0,drive=nor')
        return Path(nor)

    def _wait_for_pbp_shell(self):
        for marker in ('Pre-Boot Program ... (', 'Psram_init done.',
                       'goto run SPL'):
            wait_for_console_pattern(self, marker, 'PBP return')
        self._wait_for_shell()

    def test_sdk_original_pbp(self):
        self._add_sdk_nor(run_pbp=True)
        for _ in range(2):
            self.vm.launch()
            self._wait_for_pbp_shell()
            self.vm.shutdown()

    def test_sdk_nor_backup_pbp(self):
        nor = self._add_sdk_nor(run_pbp=True)
        backup = 128 * 1024
        with nor.open('r+b') as flash:
            header = flash.read(84)
            loader_offset, = struct.unpack_from('<I', header, 80)
            flash.seek(loader_offset)
            loader_size, = struct.unpack_from('<I', flash.read(16), 12)
            flash.seek(0)
            boot_image = flash.read(loader_offset + loader_size)
            self.assertLessEqual(backup + len(boot_image), 512 * 1024)
            flash.seek(4)
            flash.write(bytes([header[4] ^ 1]))
            flash.seek(backup)
            flash.write(boot_image)
        self.vm.launch()
        self._wait_for_pbp_shell()

    def test_sdk_corrupt_pbp(self):
        nor = self._add_sdk_nor(console=0, run_pbp=True)
        with nor.open('r+b') as flash:
            size, = struct.unpack_from('<I', flash.read(16), 12)
            flash.seek(0)
            container = bytearray(flash.read(size))
            pbp_offset, = struct.unpack_from('<I', container, 72)
            checksum, = struct.unpack_from('<I', container, 4)
            container[pbp_offset + 8] ^= 1
            change = 1 if container[pbp_offset + 8] & 1 else -1
            struct.pack_into('<I', container, 4, (checksum - change) & 0xffffffff)
            flash.seek(0)
            flash.write(container)
        self.vm.launch()
        wait_for_console_pattern(self, 'Demo68 boot ROM: invalid PBP resources')

    def test_sdk_display(self):
        build = os.getenv('MESON_BUILD_ROOT')
        if build and '#define CONFIG_ARTINCHIP_VE_JPEG' not in (
                Path(build) / 'config-host.h').read_text().splitlines():
            self.skipTest('ArtInChip VE JPEG support is unavailable')
        self._add_sdk_nor()
        self.vm.launch()
        self._wait_for_shell()
        self._check_display()

    def test_sdk_nor(self):
        self._add_sdk_nor()
        self.vm.launch()
        self._wait_for_shell()
        exec_command_and_wait_for_pattern(self, 'ls /rodata', 'lvgl_data')
        exec_command_and_wait_for_pattern(self, 'cat /data/readme.txt',
                                          'This is a file that stored in /data')
        exec_command_and_wait_for_pattern(self, 'test_dma_memcpy 4096',
                                          'DMA test succeed!',
                                          'DMA test fail!')
        exec_command_and_wait_for_pattern(self, 'test_can can0 123#11.22.33',
                                          'ID: 0x123 DATA: 11 22 33',
                                          'CAN read error')
        exec_command_and_wait_for_pattern(self, 'test_tsen -s 0 -n 1 -m 0',
                                          '[0] temp:', 'read data failed')
        exec_command_and_wait_for_pattern(
            self, 'echo demo68-nor-persistence /data/qemu-check.txt', 'aic />')
        exec_command_and_wait_for_pattern(self, 'umount /data', 'aic />')
        self.vm.shutdown()
        self.vm.launch()
        self._wait_for_shell()
        exec_command_and_wait_for_pattern(self, 'cat /data/qemu-check.txt',
                                          'demo68-nor-persistence')

    def test_sdk_sd_card(self):
        if not shutil.which('mformat') or not shutil.which('mcopy'):
            self.skipTest('mtools is unavailable')
        self._add_sdk_nor()
        sd = self.scratch_file('sd.raw')
        source = Path(self.scratch_file('input.txt'))
        result = Path(self.scratch_file('result.txt'))
        with open(sd, 'wb') as image:
            image.truncate(64 * 1024 * 1024)
        source.write_text('demo68-host-to-guest\n', encoding='ascii')
        subprocess.run(['mformat', '-i', sd, '::'], check=True)
        subprocess.run(['mcopy', '-i', sd, source, '::input.txt'], check=True)

        self.vm.add_args('-drive', f'if=none,format=raw,id=sd,file={sd}',
                         '-device', 'sd-card,bus=sdmc1,drive=sd')
        self.vm.launch()
        mount = 'device[sd1] to /sdcard ok.'
        if mount.encode() not in self._wait_for_shell():
            wait_for_console_pattern(self, mount)
        exec_command_and_wait_for_pattern(self, 'cat /sdcard/input.txt',
                                          'demo68-host-to-guest')
        wait_for_console_pattern(self, 'aic />')
        exec_command_and_wait_for_pattern(
            self, 'echo demo68-guest-to-host /sdcard/output.txt', 'aic />',
            'open file:/sdcard/output.txt failed!')
        exec_command_and_wait_for_pattern(self, 'umount /sdcard', 'aic />')
        self.vm.shutdown()
        subprocess.run(['mcopy', '-i', sd, '::output.txt', result], check=True)
        self.assertEqual(result.read_bytes(), b'demo68-guest-to-host')


if __name__ == '__main__':
    QemuSystemTest.main()
