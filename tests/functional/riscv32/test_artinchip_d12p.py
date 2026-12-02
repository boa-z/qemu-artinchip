# SPDX-License-Identifier: GPL-2.0-or-later

import os
from pathlib import Path
import shutil
import socket
import subprocess
import time

from qemu_test import QemuSystemTest, skipIfMissingCommands
from qemu_test import wait_for_console_pattern
from qemu_test import exec_command_and_wait_for_pattern


class ArtInChipD126(QemuSystemTest):
    timeout = 90

    def _build_sdk_probe(self, probe, hal_source):
        sdk = os.getenv('QEMU_TEST_LUBAN_LITE')
        if not sdk:
            self.skipTest('Set QEMU_TEST_LUBAN_LITE to the Luban-Lite SDK')
        sdk = Path(sdk).resolve()
        hal = sdk / 'bsp/artinchip/hal' / hal_source
        compiler = sdk / 'toolchain/bin/riscv64-unknown-elf-gcc'
        directory = Path(self.scratch_file('rtconfig.h')).parent
        (directory / 'rtconfig.h').write_text(
            '#define KERNEL_BAREMETAL\n#define PLATFORM_LUBANLITE\n'
            '#define CPU_BASE 0x20000000\n#define CACHE_LINE_SIZE 32\n'
            '#define AIC_LOG_LEVEL 0\n#define AIC_CANFD_FILTER_MAX_CNT 16\n')
        entry = directory / 'start.S'
        entry.write_text('.text\n.globl _start\n_start:\n'
                         'li sp, 0x30048000\ncall run_probe\n1: j 1b\n')
        firmware = directory / 'probe.elf'
        includes = [directory, hal.parent, sdk / 'bsp/common/include',
                    sdk / 'bsp/artinchip/sys/d12p/include',
                    sdk / 'bsp/artinchip/include/hal',
                    sdk / 'bsp/artinchip/include/uapi',
                    sdk / 'bsp/artinchip/include/drv_bare',
                    sdk / 'kernel/common/include/osal',
                    sdk / 'packages/artinchip/mpp/include']
        subprocess.run([compiler, '-march=rv32imac', '-mabi=ilp32', '-Os',
                        '-nostdlib', '-fno-builtin', '-msmall-data-limit=0',
                        '-ffunction-sections', '-Wl,--gc-sections,--no-relax',
                        '-Wl,-Ttext=0x30040000', *(f'-I{p}' for p in includes),
                        entry, self.data_file('riscv32', probe), hal,
                        '-o', firmware], check=True)
        return firmware

    def _launch_sdk_probe(self, firmware, *args):
        self.set_machine('artinchip-d12p-d126-demo124-nor')
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args('-bios', 'none', '-device',
                         f'loader,file={firmware},cpu-num=0', *args)
        self.vm.launch()

    def test_sdk_dvp_nv16(self):
        firmware = self._build_sdk_probe('artinchip_d12p_dvp.c',
                                         'dvp/v2/hal_dvp.c')
        path = os.path.join(self.socket_dir().name, 'video.sock')
        self._launch_sdk_probe(
            firmware, '-chardev',
            f'socket,id=video,path={path},server=on,wait=off', '-device',
            'digital-video-input,chardev=video,sink=/machine/soc/dvp,'
            'encoding=yuv422,width=4,height=2')
        wait_for_console_pattern(self, 'DVP ready')
        with socket.socket(socket.AF_UNIX) as video:
            video.connect(path)
            video.sendall(bytes(range(16)))
            wait_for_console_pattern(self, 'DVP next',
                                     failure_message='DVP no HNUM')
            video.sendall(bytes(range(16, 32)))
            wait_for_console_pattern(self, 'DVP NV16 passed',
                                     failure_message='DVP plane mismatch')

    def test_sdk_canfd_pio(self):
        firmware = self._build_sdk_probe('artinchip_d12p_canfd.c',
                                         'canfd/aic_hal_canfd.c')
        self._launch_sdk_probe(firmware)
        wait_for_console_pattern(self, 'CAN FD loopback passed',
                                 failure_message='CAN FD mismatch')

    def _vendor_nor(self):
        image = os.environ.get('QEMU_TEST_D126_NOR')
        if not image:
            self.skipTest('Set QEMU_TEST_D126_NOR to a stock D126 NOR image')
        return image

    def _launch(self, image, sd=None):
        gcc = shutil.which('riscv64-unknown-elf-gcc')
        objcopy = shutil.which('riscv64-unknown-elf-objcopy')
        if not gcc or not objcopy:
            self.skipTest('RISC-V bare-metal toolchain is unavailable')

        source = Path(self.data_file()).parents[1] / 'roms' / 'artinchip'
        elf = self.scratch_file('d126-rom.elf')
        rom = self.scratch_file('d126-rom.bin')
        subprocess.run([gcc, '-DARTINCHIP_ROM_D12P', '-DARTINCHIP_BOOT_NOR=1',
                        '-march=rv32imac_zifencei',
                        '-mabi=ilp32', '-Os', '-ffreestanding', '-nostdlib',
                        '-Wl,--build-id=none', '-T', source / 'boot.ld',
                        source / 'start.S', source / 'boot.c', '-o', elf],
                       check=True)
        subprocess.run([objcopy, '-O', 'binary', elf, rom], check=True)

        self.set_machine('artinchip-d12p-d126-demo124-nor')
        self.require_accelerator('tcg')
        self.vm.set_console()
        drive = f'if=none,id=nor,format=raw,snapshot=on,file={image}'
        self.vm.add_args('-accel', 'tcg', '-bios', rom, '-audio', 'driver=none',
                         '-drive', drive,
                         '-device', 'w25q128,bus=qspi0,drive=nor')
        if sd:
            self.vm.add_args('-drive', f'if=none,id=sd,format=raw,file={sd}',
                             '-device', 'sd-card,bus=sdmc1,drive=sd')
        self.vm.launch()

    def _wait_for_shell(self, watchdog=False):
        markers = ['D126 boot ROM: SPI NOR PBP2', 'Psram_init done.',
                   'tinySPL (full)', 'FDT CRC32 verify OK.',
                   'Welcome to ArtInChip Luban-Lite']
        if watchdog:
            markers.append('Reset action: Watchdog-Reset')
        output = b''
        for marker in [*markers, 'aic />']:
            output += wait_for_console_pattern(self, marker)
        return output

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
        self._launch(self._vendor_nor())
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

    @skipIfMissingCommands('mformat', 'mcopy')
    def test_vendor_sd_card(self):
        image = self._vendor_nor()
        sd = self.scratch_file('sd.raw')
        source = Path(self.scratch_file('input.txt'))
        result = Path(self.scratch_file('result.txt'))
        with open(sd, 'wb') as flash:
            flash.truncate(64 * 1024 * 1024)
        source.write_text('d126-host-to-guest\n', encoding='ascii')
        subprocess.run(['mformat', '-i', sd, '::'], check=True)
        subprocess.run(['mcopy', '-i', sd, source, '::input.txt'], check=True)

        self._launch(image, sd=sd)
        mount = 'device[sd1] to /sdcard ok.'
        if mount.encode() not in self._wait_for_shell():
            wait_for_console_pattern(self, mount)
        exec_command_and_wait_for_pattern(
            self, 'cat /sdcard/input.txt', 'd126-host-to-guest',
            failure_message='Open /sdcard/input.txt failed')
        wait_for_console_pattern(self, 'aic />')
        exec_command_and_wait_for_pattern(
            self, 'echo d126-guest-to-host /sdcard/output.txt', 'aic />',
            failure_message='open file:/sdcard/output.txt failed!')
        self.vm.shutdown()

        subprocess.run(['mcopy', '-i', sd, '::output.txt', result], check=True)
        self.assertEqual(result.read_bytes(), b'd126-guest-to-host')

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
