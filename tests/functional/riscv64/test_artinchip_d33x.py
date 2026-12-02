# SPDX-License-Identifier: GPL-2.0-or-later

import gzip
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import time

from qemu_test import (QemuSystemTest, exec_command_and_wait_for_pattern,
                       wait_for_console_pattern)


class ArtInChipD33x(QemuSystemTest):
    timeout = 90

    def riscv64_tools(self):
        gcc = (os.getenv('QEMU_TEST_RISCV64_GCC') or
               shutil.which('riscv64-unknown-elf-gcc') or
               shutil.which('riscv64-linux-gnu-gcc'))
        if not gcc:
            self.skipTest('RISC-V cross compiler is unavailable')

        objcopy = subprocess.check_output([gcc, '-print-prog-name=objcopy'],
                                          text=True).strip()
        return gcc, objcopy

    def build_boot_rom(self, hart_test=False, rt_test=False, nor=False,
                       mmc=False):
        gcc, objcopy = self.riscv64_tools()
        source = Path(self.data_file()).parents[1] / 'roms' / 'artinchip'
        elf = self.scratch_file('d33x-rom.elf')
        rom = self.scratch_file('d33x-rom.bin')
        if rt_test:
            asm = self.scratch_file('rt-start.S')
            Path(asm).write_text('''
.section .text.entry, "ax"
.globl _start
_start:
    li t0, 0x08020000
    la a0, rt_entry
    la a1, rt_end
    lw a2, 0x184(t0)
    li a3, 0x30040000
    bne a2, a3, failed
copy_rt:
    lbu a3, 0(a0)
    sb a3, 0(a2)
    addi a0, a0, 1
    addi a2, a2, 1
    bltu a0, a1, copy_rt
    fence iorw, iorw
    li t2, 0x08020fe8
    li t3, 0xa1c00180
    li t4, 0x104f0000
    li t6, 3
restart_rt:
    li t1, 0x00010000
    sw t3, 0(t2)
    sw t1, 0x180(t0)
    li t5, 0x12345678
    add t5, t5, t6
    sw t5, 0x14(t4)
    li t1, 0x01010000
    sw t3, 0(t2)
    sw t1, 0x180(t0)
wait_reply:
    lw t1, 0xc(t4)
    srli t1, t1, 11
    andi t1, t1, 1
    beqz t1, wait_reply
    lw t1, 0x1c(t4)
    addi t5, t5, 1
    bne t1, t5, failed
    li t1, 0x800
    sw t1, 0xc(t4)
    addi t6, t6, -1
    bnez t6, restart_rt
    li a0, 82
    j report
    .balign 64
rt_entry:
    csrr t0, mscratch
    bnez t0, failed_rv32
    csrr t0, misa
    srli t0, t0, 30
    li t1, 1
    bne t0, t1, failed_rv32
    li t0, 0x2ffff000
    li t1, 0x40200
    sw t1, 0(t0)
    lw t2, 0(t0)
    bne t1, t2, failed_rv32
    li t1, 0x18
    sw t1, 4(t0)
    lw t2, 4(t0)
    bne t1, t2, failed_rv32
    li t0, 0x2000bff8
    lw t1, 0(t0)
wait_tick:
    lw t2, 0(t0)
    beq t1, t2, wait_tick
    li t3, 0x20004000
    li t4, -1
    sw t4, 4(t3)
    lw t1, 4(t0)
    lw t2, 0(t0)
    lw t5, 4(t0)
    bne t1, t5, wait_tick
    addi t5, t2, 1024
    sltu t2, t5, t2
    add t1, t1, t2
    sw t5, 0(t3)
    sw t1, 4(t3)
    la t0, rt_timer_trap
    ori t0, t0, 3
    csrw mtvec, t0
    li t0, 0x20801164
    sb zero, 1(t0)
    li t2, 0x2080101c
    li t1, 0xff
    sb t1, 3(t2)
    li t1, 1
    sb t1, 1(t2)
    li s0, 0
    csrsi mstatus, 8
wait_timer:
    beqz s0, wait_timer
    csrci mstatus, 8
    sb zero, 1(t2)
    lbu t1, 0(t2)
    bnez t1, failed_rv32
    la t0, rt_mailbox_trap
    ori t0, t0, 3
    csrw mtvec, t0
    li t0, 0x20801164
    li t1, 0xff
    sb t1, 3(t0)
    li t1, 1
    sb t1, 1(t0)
    li t4, 0x104f1000
    li t1, 0x800
    sw t1, 8(t4)
    li sp, 0x30043000
    li t0, 0x30044000
    csrw mscratch, t0
    li t0, 0x30000
    csrs 0x7e1, t0
    li t5, 0x56789abc
    li s0, 0
    csrsi mstatus, 8
wait_irq_return:
    beqz s0, wait_irq_return
    li t0, 0x30043000
    bne sp, t0, failed_rv32
    csrr t0, mscratch
    li t1, 0x30044000
    bne t0, t1, failed_rv32
    csrr t0, 0x346
    bnez t0, failed_rv32
    li t0, 0x56789abc
    bne t5, t0, failed_rv32
    addi s0, s0, 1
    sw s0, 0x14(t4)
    j rt_park
    .balign 64
rt_timer_trap:
    csrr t0, mcause
    bgez t0, failed_rv32
    andi t0, t0, 0xff
    li t1, 7
    bne t0, t1, failed_rv32
    sw t4, 4(t3)
    sw t4, 0(t3)
    li s0, 1
    mret
    .balign 64
rt_mailbox_trap:
    .insn 4, 0x0040000b
    li t0, 0x30044000 - 72
    bne sp, t0, failed_rv32
    csrr t0, mscratch
    li t1, 0x30043000
    bne t0, t1, failed_rv32
    csrr t0, 0x346
    bgez t0, failed_rv32
    csrr t0, mcause
    bgez t0, failed_rv32
    andi t0, t0, 0xff
    li t1, 89
    bne t0, t1, failed_rv32
    lw s0, 0x1c(t4)
    li t5, 0x800
    sw t5, 0x0c(t4)
    .insn 4, 0x0050000b
failed_rv32:
    li t4, 0x104f1000
    sw zero, 0x14(t4)
rt_park:
    wfi
    j rt_park
rt_end:
failed:
    li a0, 70
report:
    li t0, 0x18710000
    sb a0, 0(t0)
    li a0, 10
    sb a0, 0(t0)
park:
    wfi
    j park
''')
            sources = [asm]
        elif hart_test:
            asm = self.scratch_file('hart-start.S')
            Path(asm).write_text('''
.section .text.entry, "ax"
.globl _start
_start:
    csrr t0, mhartid
    bnez t0, failed
    li t0, 0x18020000
    li t1, 0x30040000
    li t2, 0xa1c00190
    li t3, 0x18020fe8
    la a0, first_entry
    sw a0, 0x194(t0)
    li a0, 0x01010000
    sw a0, 0x190(t0)
    lw a1, 0x190(t0)
    bnez a1, failed
    sw t2, 0(t3)
    sw a0, 0x190(t0)
wait_first:
    lw a1, 0(t1)
    beqz a1, wait_first
    li a2, 1
    bne a1, a2, failed
    sw t2, 0(t3)
    sw zero, 0x190(t0)
    la a1, second_entry
    sw a1, 0x194(t0)
    sw t2, 0(t3)
    sw a0, 0x190(t0)
    j park
first_entry:
    li t1, 0x30040000
    csrr t0, mhartid
    sw t0, 0(t1)
    j park
second_entry:
    csrr t0, mhartid
    li t1, 1
    bne t0, t1, failed
    li a0, 49
    j report
failed:
    li a0, 70
report:
    li t0, 0x18710000
    sb a0, 0(t0)
    li a0, 10
    sb a0, 0(t0)
park:
    wfi
    j park
''')
            sources = [asm]
        else:
            sources = [source / 'start.S', source / 'boot.c']
        arch = 'rv32i' if rt_test else 'rv64imac'
        abi = 'ilp32' if rt_test else 'lp64'
        subprocess.run([gcc, '-DARTINCHIP_ROM_D33X',
                        f'-DARTINCHIP_BOOT_NOR={int(nor)}',
                        f'-DARTINCHIP_BOOT_MMC={int(mmc)}',
                        f'-march={arch}_zicsr_zifencei',
                        f'-mabi={abi}', '-Os', '-ffreestanding', '-fno-pie',
                        '-fno-stack-protector', '-nostdlib', '-static',
                        '-Wl,--build-id=none', '-T', source / 'boot.ld',
                        *sources, '-o', elf],
                       check=True)
        subprocess.run([objcopy, '-O', 'binary', elf, rom], check=True)
        return rom

    def test_secondary_hart_reset_entry(self):
        self.set_machine('artinchip-d33x-demo132-nand')
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args('-bios', self.build_boot_rom(hart_test=True))
        self.vm.launch()
        wait_for_console_pattern(self, '1', failure_message='F')

    def test_realtime_hart_mailbox(self):
        self.set_machine('artinchip-d33x-demo132-nand')
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args('-bios', self.build_boot_rom(rt_test=True),
                         '-smp', '3')
        self.vm.launch()
        wait_for_console_pattern(self, 'R', failure_message='F')

    def test_mixed_width_gdb(self):
        gdb = shutil.which('gdb-multiarch')
        if not gdb:
            self.skipTest('gdb-multiarch is unavailable')
        self.set_machine('artinchip-d33x-demo132-nand')
        self.require_accelerator('tcg')
        with tempfile.TemporaryDirectory(prefix='d33x-gdb-') as directory:
            socket = Path(directory) / 'gdb'
            self.vm.add_args('-S', '-bios', 'none', '-smp', '3', '-gdb',
                             f'unix:{socket},server=on,wait=off')
            self.vm.launch()
            result = subprocess.run([
                gdb, '-nx', '-batch',
                '-ex', f'target extended-remote {socket}',
                '-ex', 'printf "Application hart width: %u\\n", sizeof($pc)',
                '-ex', 'add-inferior', '-ex', 'inferior 2', '-ex', 'attach 2',
                '-ex', 'printf "Real-time hart width: %u\\n", sizeof($pc)',
                '-ex', 'printf "Real-time hart ID: %u\\n", $mhartid',
                '-ex', 'printf "Real-time interrupt level: %u\\n", $mintstatus',
                '-ex', 'set $mtvt = 0x40100200',
                '-ex', 'printf "Real-time vector table: %#x\\n", $mtvt',
                '-ex', 'inferior 1',
                '-ex', 'printf "Application hart CLIC CSR absent: %u\\n", '
                       '$_isvoid($mintstatus)',
            ], capture_output=True, text=True, timeout=15, check=False)
            self.vm.shutdown()
        output = result.stdout + result.stderr
        self.assertEqual(result.returncode, 0, output)
        self.assertIn('Application hart width: 8', output)
        self.assertIn('Real-time hart width: 4', output)
        self.assertIn('Real-time hart ID: 2', output)
        self.assertIn('Real-time interrupt level: 0', output)
        self.assertIn('Real-time vector table: 0x40100200', output)
        self.assertIn('Application hart CLIC CSR absent: 1', output)

    def launch_with_nand(self, image, rom, *args,
                         machine='artinchip-d33x-demo132-nand', console_index=0):
        self.set_machine(machine)
        self.require_accelerator('tcg')
        self.vm.set_console(console_index=console_index)
        self.vm.add_args('-bios', rom, '-drive',
                         f'if=none,id=nand,format=raw,snapshot=on,file={image}',
                         '-device', 'w25n01gv,bus=qspi0,drive=nand', *args)
        self.vm.launch()

    def demo_touch_position(self, x, y, press=False):
        position = [
            {'type': 'abs', 'data': {'axis': axis, 'value':
                                     (point * 32768 + extent - 1) // extent}}
            for axis, point, extent in (('x', x, 1024), ('y', y, 600))
        ]
        if press:
            position.append(
                {'type': 'btn', 'data': {'button': 'left', 'down': True}})
        self.vm.cmd('input-send-event', events=position)

    def demo_touch_press(self, x, y, size):
        self.vm.cmd('qom-set', path='/machine/soc/touchscreen',
                    property='contact-size', value=size)
        self.demo_touch_position(x, y, press=True)

    def demo_touch_release(self):
        self.vm.cmd('input-send-event', events=[
            {'type': 'btn', 'data': {'button': 'left', 'down': False}},
        ])

    def check_demo_calibration_scanout(self, x, y):
        frame = Path(self.scratch_file('demo-calibration.ppm'))
        header = b'P6\n1024 600\n255\n'
        offsets = [len(header) + (row * 1024 + column) * 3
                   for column, row in ((x - 5, y), (x, y - 5))]
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            self.vm.cmd('screendump', filename=str(frame))
            image = frame.read_bytes()
            if (image.startswith(header) and
                    len(image) == len(header) + 1024 * 600 * 3 and
                    all(image[offset:offset + 3] == b'\xff\xff\xff'
                        for offset in offsets)):
                return
            time.sleep(0.1)
        self.fail(f'Demo calibration cross at ({x}, {y}) is not visible')

    def calibrate_demo_touch(self):
        for index, (x, y, marker) in enumerate((
                (50, 50, 'Top left : X'),
                (974, 50, 'Top right : X'),
                (974, 550, 'Bot right : X'),
                (50, 550, 'Bot left : X'),
                (512, 300, 'Center : X'))):
            self.check_demo_calibration_scanout(x, y)
            self.demo_touch_press(x, y, 16 + index * 3)
            time.sleep(0.08)
            self.demo_touch_release()
            wait_for_console_pattern(self, marker)

    def boot_vendor_demo_nand(self, *args):
        image = os.getenv('QEMU_TEST_D33X_DEMO_NAND')
        if not image:
            self.skipTest('Set QEMU_TEST_D33X_DEMO_NAND to a Demo NAND backend')
        self.launch_with_nand(image, self.build_boot_rom(), '-global',
                              'artinchip-d33x-ddr.'
                              'experimental-demo132-training=on', *args,
                              machine='artinchip-d33x-demo', console_index=1)
        for marker in ('DRAM SIZE: 256 MB', 'DDR3 initialized', 'U-Boot SPL'):
            wait_for_console_pattern(self, marker,
                                     failure_message='DDR init failed')
        wait_for_console_pattern(self, 'Starting kernel',
                                 failure_message='cmdq finish timeout')
        for marker in ('Brought up 1 node, 2 CPUs',
                       'fb0: artinchipdrmfb frame buffer device',
                       'VFS: Mounted root (ubifs filesystem)',
                       'Starting test_lvgl: xres = 1024, yres = 600'):
            wait_for_console_pattern(self, marker)
        self.calibrate_demo_touch()
        wait_for_console_pattern(self, '[aic@] #')

    def test_vendor_demo_nand(self):
        card = Path(self.scratch_file('demo-sd.raw'))
        with card.open('wb') as image:
            image.write(b'aic-sdmc1-source')
            image.truncate(16 << 20)
        self.boot_vendor_demo_nand(
            '-drive', f'if=none,id=card,format=raw,snapshot=on,file={card}',
            '-device', 'sd-card,bus=sdmc1,drive=card')
        exec_command_and_wait_for_pattern(
            self, 'test -s /etc/pointercal && '
            'pid=$(cat /var/run/test_lvgl.pid) && '
            'test "$(cat /proc/$pid/comm)" = test_lvgl '
            '&& printf "AIC_%s_%s\\n" LVGL RUNNING', 'AIC_LVGL_RUNNING')
        exec_command_and_wait_for_pattern(
            self, 'test "$(dd if=/dev/mmcblk0 bs=16 count=1 2>/dev/null)" '
            '= aic-sdmc1-source && '
            'printf aic-sdmc1-write! | '
            'dd of=/dev/mmcblk0 bs=16 seek=32 conv=notrunc 2>/dev/null && '
            'printf "AIC_%s_%s\\n" SDMC WRITTEN', 'AIC_SDMC_WRITTEN')
        exec_command_and_wait_for_pattern(
            self, 'echo demo-nand > /etc/.qemu-reboot && sync && '
            'printf "AIC_%s_%s\\n" NAND SYNCED', 'AIC_NAND_SYNCED')
        self.vm.cmd('system_reset')
        wait_for_console_pattern(self, 'DRAM SIZE: 256 MB')
        wait_for_console_pattern(self, '[aic@] #',
                                 failure_message='xres = 1024, yres = 600')
        exec_command_and_wait_for_pattern(
            self, 'test -s /etc/pointercal && '
            'test "$(cat /etc/.qemu-reboot)" = demo-nand && '
            'printf "AIC_%s_%s\\n" NAND PERSISTED', 'AIC_NAND_PERSISTED')
        exec_command_and_wait_for_pattern(
            self, 'test "$(dd if=/dev/mmcblk0 bs=16 skip=32 count=1 '
            '2>/dev/null)" = aic-sdmc1-write! && '
            'printf "AIC_%s_%s\\n" SDMC PERSISTED', 'AIC_SDMC_PERSISTED')
        with card.open('rb') as image:
            image.seek(512)
            self.assertEqual(image.read(16), bytes(16))

    def test_vendor_demo_nor(self):
        self.check_vendor_demo_nor('QEMU_TEST_D33X_DEMO_NOR')

    def test_linux_socketcan_ap_pair(self):
        nand = os.getenv('QEMU_TEST_D33X_NAND')
        sdk_images = os.getenv('QEMU_TEST_D33X_SDK_IMAGES')
        if not nand or not sdk_images or not shutil.which('fdtput'):
            self.skipTest('Requires Demo132 NAND, SDK images and fdtput')
        images = Path(sdk_images)
        dtb = self.scratch_file('can-pair.dtb')
        shutil.copyfile(images / 'u-boot.dtb', dtb)
        for address in ('102C0000', '102C1000'):
            subprocess.run(['fdtput', '-t', 's', dtb, f'/soc/mcan@{address}',
                            'status', 'okay'], check=True)

        self.set_machine('artinchip-d33x-demo132-nand')
        self.vm.set_console()
        self.vm.add_args('-machine', 'canbus0=pair,canbus1=pair',
                         '-object', 'can-bus,id=pair', '-nic', 'none',
                         '-bios', str(images / 'fw_dynamic.bin'),
                         '-kernel', str(images / 'Image'), '-dtb', dtb,
                         '-drive', f'if=none,id=nand,format=raw,snapshot=on,file={nand}',
                         '-device', 'w25n01gv,bus=qspi0,drive=nand',
                         '-append', 'console=ttyS0,115200n8 earlycon=sbi '
                         'init=/linuxrc clk_ignore_unused mtdparts=spi0.0:'
                         '512k(spl),1536k(uboot),256k(userid),256k(bbt),'
                         '256k(env),256k(env_r),256k(falcon),768K(logo),'
                         '32m(kernel),16m(recovery),64m(ubiroot),-(ubisystem) '
                         'ubi.mtd=10 root=ubi0:rootfs rootfstype=ubifs')
        self.vm.launch()
        wait_for_console_pattern(self, '[aic@] #')
        for interface in ('can0', 'can1'):
            device = f'/sys/class/net/{interface}/device'
            exec_command_and_wait_for_pattern(
                self, f'echo 0 >{device}/enable_dma && '
                f'echo 1 >{device}/enable_dmu && '
                f'test "$(cat {device}/enable_dma)" = 0 && '
                f'test "$(cat {device}/enable_dmu)" = 1 && '
                f'ip link set {interface} type can bitrate 500000 '
                f'dbitrate 2000000 fd on && ip link set {interface} up && '
                f'echo CAN_READY_{interface[-1]}_$(cat /sys/class/net/'
                f'{interface}/mtu) || printf "CAN_%s\\n" FAILED',
                f'CAN_READY_{interface[-1]}_72', failure_message='CAN_FAILED')

        def exchange(sender, receiver, tx, rx, payload):
            exec_command_and_wait_for_pattern(
                self, f'candump -L -n 12 -T 5000 {receiver} >/tmp/can.rx & '
                'listener=$!; sleep 1; : >/tmp/can.expected; '
                'for i in $(seq 1 12); do tail=$(printf %02X $i); '
                f'echo {rx}{payload}$tail >>/tmp/can.expected; '
                f'cansend {sender} {tx}{payload}$tail || break; done; '
                'wait "$listener" && awk \'{print $NF}\' /tmp/can.rx '
                '>/tmp/can.frames && test "$(wc -l </tmp/can.frames)" -eq 12 '
                '&& test "$(cat /tmp/can.frames)" = "$(cat /tmp/can.expected)" '
                f'&& printf "CAN_%s_%s\\n" {receiver} MATCHED '
                '|| printf "CAN_%s\\n" FAILED',
                f'CAN_{receiver}_MATCHED', failure_message='CAN_FAILED')

        classic = ('321#', '321#', 'A1B2C3')
        fd = ('01234567##1', '01234567##5', bytes(range(63)).hex().upper())
        exchange('can0', 'can1', *classic)
        exchange('can1', 'can0', *fd)
        for counter in ('0x102c03c8', '0x102c13c8'):
            exec_command_and_wait_for_pattern(
                self, f'test "$(( $(devmem {counter} 32) ))" '
                '= $((0x0c000c0c)) && printf "CAN_%s\\n" PIO '
                '|| printf "CAN_%s\\n" FAILED', 'CAN_PIO',
                failure_message='CAN_FAILED')
        exec_command_and_wait_for_pattern(
            self, 'ip link set can1 down && '
            'echo 1 >/sys/class/net/can1/device/enable_dma && '
            'ip link set can1 up && printf "CAN_%s\\n" DMA '
            '|| printf "CAN_%s\\n" FAILED', 'CAN_DMA',
            failure_message='CAN_FAILED')
        exchange('can0', 'can1', *classic)
        exchange('can0', 'can1', *fd)
        exchange('can1', 'can0', *classic)
        exchange('can1', 'can0', *fd)

    def test_vendor_demo_falcon_nor(self):
        self.check_vendor_demo_nor('QEMU_TEST_D33X_DEMO_FALCON_NOR',
                                   squashfs=True)

    def check_vendor_demo_nor(self, variable, squashfs=False):
        image = os.getenv(variable)
        if not image:
            self.skipTest(f'Set {variable} to a Demo NOR backend')
        self.set_machine('artinchip-d33x-demo')
        self.require_accelerator('tcg')
        self.vm.set_console(console_index=1)
        self.vm.add_args('-bios', self.build_boot_rom(nor=True), '-global',
                         'artinchip-d33x-ddr.'
                         'experimental-demo132-training=on', '-drive',
                         f'if=none,id=nor,format=raw,snapshot=on,file={image}',
                         '-device', 'w25q256,bus=qspi0,drive=nor')
        self.vm.launch()
        for marker in ('DRAM SIZE: 256 MB', 'PBP return', 'U-Boot SPL',
                       '[SPL]: Boot device = 4(BD_SPINOR)',
                       'Jumping to U-Boot via RISC-V OpenSBI',
                       'SF: Detected w25q256'):
            wait_for_console_pattern(self, marker)
        wait_for_console_pattern(self, 'Starting kernel',
                                 failure_message='IDMA timeout')
        if squashfs:
            self.calibrate_demo_falcon_touch()
        else:
            for marker in ('Brought up 1 node, 2 CPUs',
                           'VFS: Mounted root (jffs2 filesystem)'):
                wait_for_console_pattern(self, marker)
        wait_for_console_pattern(self, '[aic@] #')
        self.check_demo_nor_root(squashfs, after_reset=False)
        self.vm.cmd('system_reset')
        wait_for_console_pattern(self, 'DRAM SIZE: 256 MB')
        wait_for_console_pattern(self, 'Jumping to Linux via RISC-V OpenSBI',
                                 failure_message='IDMA timeout')
        if squashfs:
            self.calibrate_demo_falcon_touch()
        wait_for_console_pattern(self, '[aic@] #',
                                 failure_message='IDMA timeout')
        self.check_demo_nor_root(squashfs, after_reset=True)

    def calibrate_demo_falcon_touch(self):
        wait_for_console_pattern(self,
                                 'Starting test_lvgl: xres = 1024, yres = 600')
        self.calibrate_demo_touch()

    def check_demo_nor_root(self, squashfs, after_reset):
        if squashfs:
            command = ('grep -qw root=/dev/mtdblock9 /proc/cmdline && '
                       'grep -q " / squashfs ro," /proc/mounts && '
                       'test "$(cat /sys/devices/system/cpu/online)" = 0-1')
        elif after_reset:
            command = 'test "$(cat /etc/.qemu-reboot)" = demo-nor'
        else:
            command = 'echo demo-nor > /etc/.qemu-reboot && sync'
        exec_command_and_wait_for_pattern(
            self, f'{command} && printf "AIC_%s_%s\\n" NOR VERIFIED || '
            'printf "AIC_%s_%s\\n" NOR FAILED', 'AIC_NOR_VERIFIED',
            failure_message='AIC_NOR_FAILED')

    def test_vendor_demo_nand_lvgl(self):
        module = os.getenv('QEMU_TEST_D33X_ARTVG_MODULE')
        if not module:
            self.skipTest('Set QEMU_TEST_D33X_ARTVG_MODULE to an SDK module')
        payload = gzip.compress(Path(module).read_bytes(), mtime=0)
        self.boot_vendor_demo_nand('-global',
                                  'artinchip-artvg.experimental-affine-clip=on')
        exec_command_and_wait_for_pattern(
            self, '/etc/init.d/S05lvgl stop; test ! -e /dev/artvg && '
            'test -S /tmp/mpp_disp_server.sock && '
            'old_tty=$(stty -g) && stty raw -echo && '
            'printf "AIC_%s_%s\\n" MODULE READY && '
            f'dd bs=1 count={len(payload)} of=/tmp/artvg.ko.gz; '
            'stty "$old_tty"; gzip -dc /tmp/artvg.ko.gz > /tmp/artvg.ko && '
            'insmod /tmp/artvg.ko && test -c /dev/artvg && '
            'printf "AIC_%s_%s\\n" MODULE LOADED', 'AIC_MODULE_READY')
        self.vm.console_socket.sendall(payload)
        wait_for_console_pattern(self, 'AIC_MODULE_LOADED',
                                 failure_message='insmod:')
        exec_command_and_wait_for_pattern(
            self, '/etc/init.d/S05lvgl start && '
            'test -S /tmp/mpp_disp_server.sock && '
            'printf "AIC_%s_%s\\n" LVGL RESTARTED', 'AIC_LVGL_RESTARTED')

        self.check_demo_lvgl_swipe()

    def check_demo_lvgl_meter(self):
        frame = Path(self.scratch_file('demo-lvgl.ppm'))
        header = b'P6\n1024 600\n255\n'
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            self.vm.cmd('screendump', filename=str(frame))
            image = frame.read_bytes()
            if (image.startswith(header) and
                    len(image) == len(header) + 1024 * 600 * 3):
                pixels = image[len(header):]
                colors = {pixels[index:index + 3]
                          for index in range(0, len(pixels), 3 * 16)}
                if len(colors) >= 128 and self.demo_selected_tab(pixels, 0):
                    return frame, header
            time.sleep(0.25)
        else:
            self.fail('LVGL did not show its Meter page through MPP IPC')

    def check_demo_lvgl_swipe(self):
        frame, header = self.check_demo_lvgl_meter()
        self.demo_touch_press(880, 315, 34)
        for x in range(840, 79, -40):
            time.sleep(0.06)
            self.demo_touch_position(x, 315)
        self.demo_touch_release()
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            self.vm.cmd('screendump', filename=str(frame))
            image = frame.read_bytes()
            if image.startswith(header):
                if self.demo_selected_tab(image[len(header):], 1):
                    return
            time.sleep(0.25)
        self.fail('LVGL did not select its second page after a GT911 swipe')

    @staticmethod
    def demo_selected_tab(pixels, tab):
        first = (562 * 1024 + 464) * 3
        second = first + 32 * 3
        indicators = (pixels[first:first + 3], pixels[second:second + 3])
        return (all(len(indicator) == 3 for indicator in indicators) and
                all(channel >= 240 for channel in indicators[tab]) and
                all(70 <= channel <= 95 for channel in indicators[1 - tab]))

    def test_vendor_nand_pbp2(self):
        image = os.getenv('QEMU_TEST_D33X_NAND')
        if not image:
            self.skipTest('Set QEMU_TEST_D33X_NAND to a stock NAND backend')
        self.launch_with_nand(image, self.build_boot_rom())
        for marker in ('D33x boot ROM: SPI NAND PBP2', 'Pre-Boot Program',
                       'Going to init DDR3.', 'DRAM CLK : 936 MHz'):
            wait_for_console_pattern(self, marker)
        self.skipTestIfNoHMP()
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            control = self.vm.cmd('human-monitor-command',
                                  command_line='xp /1wx 0x18500094')
            if control.strip().endswith(': 0x1ff0fc01'):
                break
            time.sleep(0.05)
        else:
            self.fail('PBP2 did not start ZQ calibration')
        for address, expected in ((0x18400004, 1), (0x18500098, 0x80db),
                                  (0x1850009c, 0x80aa), (0x18500164, 0),
                                  (0x0900f10c, 0)):
            value = self.vm.cmd('human-monitor-command',
                                command_line=f'xp /1wx {address:#x}')
            self.assertTrue(value.strip().endswith(f': {expected:#010x}'),
                            value)

    def test_invalid_nand_table(self):
        image = self.scratch_file('bad-nand.raw')
        with open(image, 'wb') as flash:
            flash.write(b'\xff' * 2112)
            flash.truncate(65536 * 2112)
        self.launch_with_nand(image, self.build_boot_rom())
        wait_for_console_pattern(self, 'D33x boot ROM: invalid NAND page table')

    def make_slot_image(self, corrupt_checksum=False, backup=False, nor=False):
        gcc, objcopy = self.riscv64_tools()
        elf = self.scratch_file('mmc-payloads.elf')
        source = 0x44 if nor else 0x11
        spl_arg = source | (0x1000 if backup else 0)
        subprocess.run([gcc, '-x', 'assembler-with-cpp',
                        f'-DBOOT_SOURCE={source}', f'-DSPL_ARG={spl_arg}',
                        '-march=rv64i', '-mabi=lp64',
                        '-nostdlib', '-static', '-Wl,--build-id=none,-e,0',
                        '-o', elf, '-'], check=True, text=True, input=r'''
.macro check_boot_args failed, expected
    li t0, \expected
    bne a0, t0, \failed
    lw t1, 0(a1)
    li t0, 0x54414450
    bne t0, t1, \failed
.endm
.section .mmc.pbp, "ax"
    check_boot_args 1f, BOOT_SOURCE
    li t0, 0x0900f10c
    li t1, 256
    sw t1, 0(t0)
1:  ret
.section .mmc.spl, "ax"
    check_boot_args 2f, SPL_ARG
    li t0, 0x18710000
    lla t2, 3f
1:  lbu t1, 0(t2)
    beqz t1, 2f
    sw t1, 0(t0)
    addi t2, t2, 1
    j 1b
2:  j 2b
3:  .asciz "SPL ABI OK\r\n"
    .balign 4
''')

        def section(name):
            path = self.scratch_file(f'mmc-{name}.bin')
            subprocess.run([objcopy, '-j', f'.mmc.{name}', '-O', 'binary',
                            elf, path], check=True)
            return Path(path).read_bytes()

        def apply_checksum(data):
            words = struct.iter_unpack('<I', data)
            checksum = (0xffffffff - sum(word for word, in words)) & 0xffffffff
            struct.pack_into('<I', data, 4, checksum)

        def resource(magic, data):
            blob = bytearray(struct.pack('<4sIII', magic, 0, 0x10001,
                                         32 + len(data)) + bytes(16) + data)
            apply_checksum(blob)
            return blob

        spl_code = section('spl')
        pbp = resource(b'PBP2', section('pbp'))
        private = resource(b'PDAT', bytes(4))
        spl = bytearray(0x620)
        pbp_offset = 0x1f0
        private_offset = 0x3f0
        struct.pack_into('<4s7I', spl, 0, b'AIC ', 0, 0x10001, len(spl), 0,
                         len(spl_code), 0x40060000, 0x40060100)
        struct.pack_into('<4I', spl, 0x40, private_offset, len(private),
                         pbp_offset, len(pbp))
        spl[0x100:0x100 + len(spl_code)] = spl_code
        spl[pbp_offset:pbp_offset + len(pbp)] = pbp
        spl[private_offset:private_offset + len(private)] = private
        spl[-1] = 0xc3
        apply_checksum(spl)
        image = self.scratch_file('demo-slots.raw')
        with open(image, 'wb') as card:
            card.truncate((32 << 20) if nor else (8 << 30))
            base = 0 if nor else 0x4400
            if backup:
                card.seek(base + 0x40000)
                card.write(spl)
            if corrupt_checksum:
                spl[-1] ^= 1
            card.seek(base)
            card.write(spl)
        return image

    def launch_mmc_rom(self, image=None):
        self.set_machine('artinchip-d33x-demo')
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args('-bios', self.build_boot_rom(mmc=True))
        if image:
            self.vm.add_args('-drive',
                             f'if=none,id=card,format=raw,file={image}',
                             '-device', 'emmc,bus=sdmc0,drive=card')
        self.vm.launch()

    def test_mmc_boot_rom(self):
        self.launch_mmc_rom(self.make_slot_image())
        for attempt in range(2):
            if attempt:
                self.vm.cmd('system_reset')
            for marker in ('D33x boot ROM: MMC PBP2',
                           'D33x boot ROM: MMC SPL', 'SPL ABI OK'):
                wait_for_console_pattern(self, marker,
                                         failure_message='invalid')

    def test_mmc_boot_rom_corrupt_spl(self):
        self.launch_mmc_rom(self.make_slot_image(corrupt_checksum=True))
        wait_for_console_pattern(self, 'D33x boot ROM: MMC PBP2')
        wait_for_console_pattern(self, 'D33x boot ROM: invalid MMC SPL',
                                 failure_message='D33x boot ROM: MMC SPL')
        wait_for_console_pattern(self, 'trying backup SPL')
        wait_for_console_pattern(self, 'invalid PBP2 or private data',
                                 failure_message='D33x boot ROM: MMC SPL')

    def test_mmc_backup_spl(self):
        self.launch_mmc_rom(self.make_slot_image(corrupt_checksum=True,
                                                 backup=True))
        wait_for_console_pattern(self, 'trying backup SPL')
        wait_for_console_pattern(self, 'SPL ABI OK', failure_message='invalid')

    def test_nor_backup_spl(self):
        image = self.make_slot_image(corrupt_checksum=True, backup=True,
                                     nor=True)
        self.set_machine('artinchip-d33x-demo')
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args('-bios', self.build_boot_rom(nor=True), '-drive',
                         f'if=none,id=nor,format=raw,file={image}', '-device',
                         'w25q256,bus=qspi0,drive=nor')
        self.vm.launch()
        wait_for_console_pattern(self, 'trying backup SPL')
        wait_for_console_pattern(self, 'SPL ABI OK', failure_message='invalid')

    def test_mmc_boot_rom_without_card(self):
        self.launch_mmc_rom()
        wait_for_console_pattern(self,
                                 'D33x boot ROM: unreadable MMC SPL header')

    def test_vendor_demo_mmc(self):
        image = os.getenv('QEMU_TEST_D33X_DEMO_MMC')
        if not image:
            self.skipTest('Set QEMU_TEST_D33X_DEMO_MMC to a Demo eMMC backend')
        self.set_machine('artinchip-d33x-demo')
        self.require_accelerator('tcg')
        self.vm.set_console(console_index=1)
        self.vm.add_args('-bios', self.build_boot_rom(mmc=True), '-global',
                         'artinchip-d33x-ddr.'
                         'experimental-demo132-training=on', '-global',
                         'artinchip-artvg.experimental-affine-clip=on',
                         '-drive',
                         f'if=none,id=card,format=raw,snapshot=on,file={image}',
                         '-device', 'emmc,bus=sdmc0,drive=card')
        self.vm.launch()
        for marker in ('DRAM SIZE: 256 MB', 'DDR3 initialized', 'U-Boot SPL',
                       'Jumping to U-Boot via RISC-V OpenSBI',
                       'Brought up 1 node, 2 CPUs',
                       'fb0: artinchipdrmfb frame buffer device',
                       'VFS: Mounted root (ext4 filesystem)'):
            wait_for_console_pattern(
                self, marker, failure_message='Load kernel from mmc failed')
        wait_for_console_pattern(self, '[aic@] #')
        exec_command_and_wait_for_pattern(
            self, 'test -c /dev/artvg && '
            'grep -qw root=/dev/mmcblk0p10 /proc/cmdline && '
            'grep -q " / ext4 rw," /proc/mounts && '
            'printf "AIC_%s_%s\\n" MMC BOOTED || '
            'printf "AIC_%s_%s\\n" MMC FAILED', 'AIC_MMC_BOOTED',
            failure_message='AIC_MMC_FAILED')
        exec_command_and_wait_for_pattern(
            self, 'echo demo-mmc > /etc/.qemu-reboot && sync && '
            'printf "AIC_%s_%s\\n" MMC SYNCED', 'AIC_MMC_SYNCED')
        self.vm.cmd('system_reset')
        wait_for_console_pattern(self, 'DRAM SIZE: 256 MB')
        wait_for_console_pattern(self, 'Jumping to Linux via RISC-V OpenSBI')
        wait_for_console_pattern(self, '[aic@] #')
        exec_command_and_wait_for_pattern(
            self, 'test "$(cat /etc/.qemu-reboot)" = demo-mmc && '
            'printf "AIC_%s_%s\\n" MMC PERSISTED', 'AIC_MMC_PERSISTED')
        self.check_demo_lvgl_meter()

    def test_vendor_nand_demo132_training_replay(self):
        image = os.getenv('QEMU_TEST_D33X_NAND')
        if not image:
            self.skipTest('Set QEMU_TEST_D33X_NAND to a stock NAND backend')
        self.launch_with_nand(image, self.build_boot_rom(), '-global',
                              'artinchip-d33x-ddr.'
                              'experimental-demo132-training=on')
        for marker in ('D33x boot ROM: SPI NAND PBP2', 'DDR3 initialized',
                       'D33x boot ROM: SPI NAND SPL', 'Starting kernel',
                       'VFS: Mounted root (ubifs filesystem)', '[aic@] #'):
            wait_for_console_pattern(self, marker,
                                     failure_message='DDR init failed')
        output = exec_command_and_wait_for_pattern(self, 'cat /proc/mounts',
                                                   '[aic@] #')
        self.assertIn(b'ubi0:rootfs / ubifs rw,', output)
        output = exec_command_and_wait_for_pattern(
            self, '(cd /sys/module/dmatest/parameters && '
            'echo 1 > dmatest && echo 8 > iterations && '
            'echo 1 > max_channels && echo 1 > run && cat wait && '
            "dmesg | grep 'set[0-9]: summary')", '[aic@] #')
        summary = rb'-set\d+: summary (\d+) tests, (\d+) failures'
        results = set(re.findall(summary, output))
        self.assertEqual(results, {(b'8', b'0')})

    def test_linux_rpmsg_diagnostic_peer(self):
        image = os.getenv('QEMU_TEST_D33X_NAND')
        if not image:
            self.skipTest('Set QEMU_TEST_D33X_NAND to the Demo132 NAND image')
        gcc, _ = self.riscv64_tools()
        peer = self.scratch_file('rpmsg-peer.elf')
        subprocess.run([gcc, '-march=rv32imac', '-mabi=ilp32', '-Os',
                        '-ffreestanding', '-nostdlib', '-msmall-data-limit=0',
                        '-Wl,--section-start=.peer_entry=0x401e0000',
                        '-Wl,-Ttext=0x401e0100', '-o', peer,
                        self.data_file('riscv64', 'artinchip_d33x_rpmsg.c')],
                       check=True)
        self.launch_with_nand(image, self.build_boot_rom(), '-smp', '3',
                              '-device', f'loader,file={peer}', '-global',
                              'artinchip-d33x-ddr.'
                              'experimental-demo132-training=on')
        wait_for_console_pattern(self, '[aic@] #')
        exec_command_and_wait_for_pattern(
            self, 'devmem 0x08020fe8 32 0xa1c00180 && '
            'devmem 0x08020180 32 0x10000 && '
            'devmem 0x08020184 32 0x401e0000 && '
            'devmem 0x08020fe8 32 0xa1c00180 && '
            'devmem 0x08020180 32 0x1010000', '[aic@] #')
        state = '/sys/class/remoteproc/remoteproc0/state'
        for session, count in enumerate((40, 2, 2)):
            exec_command_and_wait_for_pattern(
                self, 'for i in $(seq 1 10); do test -c /dev/rsh && break; '
                'sleep 1; done; if test -c /dev/rsh && '
                f'test "$(cat {state})" = attached; then '
                'printf "PEER_%s\\n" READY; else '
                f'cat {state}; for reg in 0x104f0004 0x104f000c '
                '0x104f1004 0x104f100c; do printf "%s " "$reg"; '
                'devmem "$reg" 32; done; printf "PEER_%s\\n" UNAVAILABLE; '
                'fi', 'PEER_READY', failure_message='PEER_UNAVAILABLE')
            for index in range(count):
                exec_command_and_wait_for_pattern(
                    self, f'printf "ECHO_%d_%d\\n" {session} {index} '
                    '>/dev/rsh', f'ECHO_{session}_{index}')
            if session < 2:
                exec_command_and_wait_for_pattern(
                    self, f'echo detach > {state} && '
                    f'test "$(cat {state})" = detached && '
                    'test ! -e /dev/rsh && printf "PEER_%s\\n" DETACHED',
                    'PEER_DETACHED')
                exec_command_and_wait_for_pattern(
                    self, f'echo start > {state}', '[aic@] #')

    def check_pbp2_ddr_size(self, reported_mb, spl_load, expected, failure,
                            recover_table=False):
        def checksum_word(data):
            words = struct.iter_unpack('<I', data)
            return (0xffffffff - sum(word for word, in words)) & 0xffffffff

        version = 0x10001
        page_bytes = 2048
        spare = b'\xff' * 64
        spl = bytearray(0x200)
        pbp_code = struct.pack('<I', 0x00008067)
        if reported_mb:
            pbp_code = struct.pack('<4I', 0x0900f2b7,
                                   (reported_mb << 20) | 0x313,
                                   0x1062a623, 0x00008067)
        pbp = bytearray(32) + pbp_code
        private = bytearray(36)
        struct.pack_into('<4sIII', pbp, 0, b'PBP2', 0, version, len(pbp))
        struct.pack_into('<I', pbp, 4, checksum_word(pbp))
        struct.pack_into('<4sIII', private, 0, b'PDAT', 0, version,
                         len(private))
        struct.pack_into('<I', private, 4, checksum_word(private))
        struct.pack_into('<4s7I', spl, 0, b'AIC ', 0, version, len(spl),
                         0, 4, spl_load, spl_load + 0x100)
        struct.pack_into('<I', spl, 0x100, 0x0000006f)
        pbp_offset = 0x120
        private_offset = pbp_offset + len(pbp)
        struct.pack_into('<4I', spl, 0x40, private_offset, len(private),
                         pbp_offset, len(pbp))
        spl[pbp_offset:private_offset] = pbp
        spl[private_offset:private_offset + len(private)] = private
        struct.pack_into('<I', spl, 4, checksum_word(spl))

        table = bytearray(page_bytes)
        struct.pack_into('<4sIH', table, 0, b'AICP', 2, page_bytes)
        row = 64 if recover_table else 0
        struct.pack_into('<I', table, 20, row)
        struct.pack_into('<5I', table, 40, row + 1, 0, 0, 0, checksum_word(spl))
        struct.pack_into('<I', table, page_bytes - 4, checksum_word(table))
        image = self.scratch_file('pbp2-ddr-size.raw')
        with open(image, 'wb') as flash:
            if recover_table:
                corrupt = bytearray(table)
                struct.pack_into('<I', corrupt, 20, 0)
                flash.write(corrupt + spare)
                flash.seek(row * (page_bytes + len(spare)))
            flash.write(table + spare)
            flash.write(spl.ljust(page_bytes, b'\xff') + spare)
            flash.truncate(65536 * (page_bytes + len(spare)))
        self.launch_with_nand(image, self.build_boot_rom(), '-device',
                              'loader,addr=0x0900f10c,data=128,data-len=4')
        wait_for_console_pattern(self, 'D33x boot ROM: SPI NAND PBP2',
                                 failure_message='invalid PBP2 or private data')
        wait_for_console_pattern(self, expected, failure_message=failure)

    def test_nand_corrupt_first_table(self):
        self.check_pbp2_ddr_size(128, 0x40060000, 'SPI NAND SPL',
                                 'invalid NAND page table', recover_table=True)

    def test_pbp2_without_ddr_size(self):
        self.check_pbp2_ddr_size(0, 0x40060000,
                                 'PBP2 did not report a usable DDR size',
                                 'SPI NAND SPL')

    def test_pbp2_ddr_size_exceeds_board(self):
        self.check_pbp2_ddr_size(129, 0x40060000,
                                 'PBP2 did not report a usable DDR size',
                                 'SPI NAND SPL')

    def test_pbp2_ddr_size_truncates_spl(self):
        self.check_pbp2_ddr_size(64, 0x43ffff00, 'invalid NAND SPL',
                                 'SPI NAND SPL')

    def test_pbp2_ddr_size_exact_spl_fit(self):
        self.check_pbp2_ddr_size(64, 0x43fffe00, 'SPI NAND SPL',
                                 'invalid NAND SPL')

    def test_vendor_spl_linux_shell(self):
        image = os.getenv('QEMU_TEST_D33X_NAND')
        spl = os.getenv('QEMU_TEST_D33X_SPL')
        rom = os.getenv('QEMU_TEST_D33X_SPL_ROM')
        if not (image and spl and rom):
            self.skipTest('Set QEMU_TEST_D33X_NAND, QEMU_TEST_D33X_SPL and '
                          'QEMU_TEST_D33X_SPL_ROM for the SPL diagnostic')
        self.launch_with_nand(image, rom, '-device',
                              f'loader,file={spl},addr=0x40060100,force-raw=on',
                              '-global', 'artinchip-gpai.input-code=1335')
        for marker in ('U-Boot SPL', 'Starting kernel', 'ArtInChip GPAI Loaded',
                       'VFS: Mounted root (ubifs filesystem)', '[aic@] #'):
            wait_for_console_pattern(self, marker,
                                     failure_message='unhandled signal 11')
        output = exec_command_and_wait_for_pattern(self, 'cat /proc/mounts',
                                                   '[aic@] #')
        self.assertIn(b'ubi0:rootfs / ubifs rw,', output)
        output = exec_command_and_wait_for_pattern(
            self, 'cat /sys/bus/iio/devices/iio:device*/in_voltage15_raw',
            '[aic@] #')
        self.assertIn(b'1335', output.splitlines())
        output = exec_command_and_wait_for_pattern(self,
                                                   'devmem 0x09050ffc 32',
                                                   '[aic@] #')
        self.assertIn(b'0x00000100', output.splitlines())


if __name__ == '__main__':
    QemuSystemTest.main()
