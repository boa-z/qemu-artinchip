# SPDX-License-Identifier: GPL-2.0-or-later

from contextlib import contextmanager
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time


GATE = 0x180209a8
DATA = 0x24
FCR = 0x20
CMU = 0x18020000
DMA = 0x10000000
PLIC_CLAIM = 0x20200004
DOWN = 1 << 48
SAMPLES = [0x132, 0x784, 0x285, 0x799]
WORDS = [0x10132, 0x784, 0x285, 0x10799]
CONTACT = DOWN | sum(value << (12 * index)
                     for index, value in enumerate(SAMPLES))
BOARDS = {
    'D21x': ('riscv64', 'artinchip-d21x-d213ecv-demo', 0x19252000, 0x100,
             93, False, 12, 13, 24_000_000, 0),
    'D13x': ('riscv32', 'artinchip-d13x-d133cbv-nor', 0x19252000, 0x100,
             93, True, 12, 13, 24_000_000, 0),
    'D12P': ('riscv32', 'artinchip-d12p-d126-demo124-nor', 0x18403000, 0x201,
             93, True, 20, 24, 12_000_000, 49),
    'D33x': ('riscv64', 'artinchip-d33x-demo132-nand', 0x19252000, 0x200,
             149, False, 20, 24, 12_000_000, 79),
}


class TestVM:
    def __init__(self, process, wire):
        self.process = process
        self.wire = wire

    def qmp(self, command, **args):
        request = {'execute': command, 'arguments': args}
        self.wire.write(json.dumps(request).encode() + b'\n')
        self.wire.flush()
        while True:
            response = json.loads(self.wire.readline())
            if 'event' not in response:
                assert 'return' in response, (command, response)
                return response['return']

    def cmd(self, line):
        self.process.stdin.write(line + '\n')
        self.process.stdin.flush()
        response = self.process.stdout.readline().split()
        assert response and response[0] == 'OK', (line, response)
        return int(response[1], 0) if len(response) > 1 else None

    def write(self, address, value):
        self.cmd(f'writel {address:#x} {value:#x}')

    def read(self, address):
        return self.cmd(f'readl {address:#x}')

    def step(self, delta):
        self.cmd(f'clock_step {delta}')

    def contact(self, encoded):
        self.qmp('qom-set', path='/machine/soc/rtp', property='contact',
                 value=encoded)


@contextmanager
def vm_run(bindir, board, incoming=False, extra_args=()):
    arch, machine, *_ = board
    bios = os.getenv('QEMU_TEST_BIOS_DIR', str(bindir / 'pc-bios'))
    with tempfile.TemporaryDirectory(prefix='aic-rtp-') as scratch:
        monitor = f'{scratch}/qmp'
        args = [str(bindir / f'qemu-system-{arch}'), '-M', machine,
                '-bios', 'none', '-accel', 'qtest', '-display', 'none',
                '-monitor', 'none', '-serial', 'none', '-nic', 'none',
                '-L', bios, '-qtest', 'stdio', '-qtest-log', '/dev/null',
                '-qmp', f'unix:{monitor},server=on,wait=off']
        if incoming:
            args += ['-incoming', 'defer']
        args.extend(extra_args)
        with subprocess.Popen(args, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, text=True) as process:
            try:
                deadline = time.monotonic() + 10
                while not Path(monitor).exists():
                    assert time.monotonic() < deadline and process.poll() is None
                    time.sleep(0.02)
                with socket.socket(socket.AF_UNIX) as qmp:
                    qmp.settimeout(15)
                    qmp.connect(monitor)
                    with qmp.makefile('rwb') as wire:
                        assert 'QMP' in json.loads(wire.readline())
                        vm = TestVM(process, wire)
                        vm.qmp('qmp_capabilities')
                        yield vm
            finally:
                if process.poll() is None:
                    process.terminate()
                process.wait(timeout=8)


def irq_state(vm, irq, clic):
    if clic:
        return vm.cmd(f'readb {0x20801000 + 4 * irq:#x}') & 1
    return (vm.read(0x20001000 + 4 * (irq // 32)) >> (irq % 32)) & 1


def arm_dma(vm, base, clic, request, words):
    dest = 0x30043000 if clic else 0x40001000
    desc = 0x30041000
    mode = (2 << 28) | (2 << 12) | (1 << 26) | (1 << 16) | (1 << 9) | request
    if not clic:
        mode = (2 << 25) | (2 << 12) | request
    vm.write(CMU + 0x400, (1 << 24) | (1 << 22) | (1 << 21))
    for index, value in enumerate((0xa1c86688, mode, 128, base + DATA,
                                   dest, words * 4, 0, 0xfffffffc)):
        vm.write(desc + index * 4, value)
    vm.write(DMA + 0x108, desc)
    vm.write(DMA + 0x100, 1)
    return dest


def test_board(bindir, name, board):
    _, _, base, version, irq, clic, gate_bit, reset_bit, rate, request = board
    gate = (1 << gate_bit) | (1 << reset_bit)
    ticks = 12288
    interval = ((1_000_000_000 << 32) // rate) * ticks >> 32
    period = {0x100: ticks, 0x200: (ticks >> 12) << 16, 0x201: ticks << 4}[version]
    with vm_run(bindir, board) as vm:
        if not clic:
            vm.write(0x20000000 + 4 * irq, 1)
            vm.write(0x20002000 + 4 * (irq // 32), 1 << (irq % 32))
        vm.write(GATE, gate)
        assert vm.read(base + 0xffc) == version
        vm.write(base, 0x121)
        vm.write(base + 4, 6)
        vm.write(base + FCR, 0x406)
        vm.write(base + 0x1c, period | 2)
        vm.contact(CONTACT)
        vm.step(interval - 1)
        assert vm.read(base + FCR) >> 24 == 0
        vm.step(1)
        assert vm.read(base + FCR) >> 24 == 4
        assert irq_state(vm, irq, clic)
        if not clic:
            assert vm.read(PLIC_CLAIM) == irq
        assert [vm.read(base + DATA) for _ in WORDS] == WORDS
        vm.write(base + 4, 0x70006)
        if not clic:
            vm.write(PLIC_CLAIM, irq)
        assert not irq_state(vm, irq, clic)
        vm.write(GATE, 1 << reset_bit)
        vm.step(interval * 2)
        assert vm.read(base + FCR) >> 24 == 0
        vm.write(GATE, gate)
        for _ in range(5):
            vm.step(interval)
        assert vm.read(base + FCR) == 0x10020406
        vm.write(base + FCR, 0x20407)
        assert vm.read(base + FCR) == 0x406
        assert vm.read(base + DATA) == 0
        assert vm.read(base + FCR) == 0x40406
        vm.contact(CONTACT & ~DOWN)
        assert vm.read(base + 4) & (1 << 17)
        assert irq_state(vm, irq, clic)
        if not clic:
            assert vm.read(PLIC_CLAIM) == irq
        vm.write(GATE, 1 << gate_bit)
        vm.write(GATE, gate)
        if not clic:
            vm.write(PLIC_CLAIM, irq)
        assert vm.read(base + 4) == 0 and vm.read(base + FCR) == 0
        assert not irq_state(vm, irq, clic)
        if request:
            vm.write(base, 0x121)
            vm.write(base + FCR, (1 << 30) | 0x400)
            vm.write(base + 0x1c, 1)
            dest = arm_dma(vm, base, clic, request, len(WORDS))
            vm.contact(CONTACT)
            vm.step(10000)
            actual = [vm.read(dest + 4 * index) for index in range(4)]
            assert actual == WORDS, (name, actual, vm.read(base + FCR))
            drained = vm.read(base + FCR)
            assert (drained >> 24) & 0x1f == 0, (name, hex(drained))
        vm.qmp('system_reset')
        assert vm.read(base) == 0 and vm.read(base + FCR) == 0
    print(f'{name}: PASS FIFO samples, virtual time, IRQ/W1C, gate, reset'
          + (f', DMA request {request} and four RAM words' if request else ''),
          flush=True)


def test_migration(bindir, name, board):
    _, _, base, version, irq, clic, gate_bit, reset_bit, rate, request = board
    ticks = 12288
    interval = ((1_000_000_000 << 32) // rate) * ticks >> 32
    observed = interval // 4
    period = {0x100: ticks, 0x200: (ticks >> 12) << 16, 0x201: ticks << 4}[version]
    gate = (1 << gate_bit) | (1 << reset_bit)
    with (tempfile.TemporaryDirectory(prefix='rtpmig-') as path,
          vm_run(bindir, board) as src,
          vm_run(bindir, board, incoming=True) as dst):
        src.write(GATE, gate)
        src.write(base, 0x121)
        src.write(base + 4, 4)
        src.write(base + FCR, 0x400 | ((1 << 30) if request else 0))
        src.write(base + 0x1c, period | 2)
        src.contact(CONTACT)
        src.step(interval)
        if request:
            assert src.read(base + DATA) == WORDS[0]
        src.step(observed)
        dst.cmd(f'clock_set {interval + observed}')
        uri = f'unix:{path}/incoming'
        dst.qmp('migrate-incoming', uri=uri)
        src.qmp('migrate', uri=uri)
        for vm in (src, dst):
            deadline = time.monotonic() + 15
            while (state := vm.qmp('query-migrate'))['status'] != 'completed':
                assert state['status'] not in ('failed', 'cancelled'), state
                assert time.monotonic() < deadline, state
                time.sleep(0.02)
        assert dst.read(GATE) == gate
        assert (dst.read(base + FCR) >> 24) & 0x1f == (3 if request else 4)
        assert irq_state(dst, irq, clic)
        elapsed = 0
        if request:
            dest = arm_dma(dst, base, clic, request, len(WORDS) - 1)
            elapsed = 10_000
            dst.step(elapsed)
            assert [dst.read(dest + index * 4) for index in range(3)] == WORDS[1:]
        else:
            assert [dst.read(base + DATA) for _ in WORDS] == WORDS
        dst.step(interval - observed - elapsed - 1)
        assert (dst.read(base + FCR) >> 24) & 0x1f == 0
        dst.step(1)
        assert (dst.read(base + FCR) >> 24) & 0x1f == 4
        assert [dst.read(base + DATA) for _ in WORDS] == WORDS
    print(f'{name}: PASS migration of FIFO, IRQ, CMU, and partial sample period'
          + (', remaining three DMA words' if request else ''),
          flush=True)


if __name__ == '__main__':
    bindir = Path(sys.argv[1]).resolve()
    for name, board in BOARDS.items():
        test_board(bindir, name, board)
        if '--migration' in sys.argv[2:]:
            test_migration(bindir, name, board)
