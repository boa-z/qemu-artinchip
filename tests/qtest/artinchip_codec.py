# SPDX-License-Identifier: GPL-2.0-or-later
"""ArtInChip codec DMA playback tests. Pass the QEMU build directory."""

from pathlib import Path
import struct
import sys
import tempfile
import wave


from artinchip_rtp import BOARDS, CMU, DMA, vm_run


CODEC = 0x18610000
CLOCK = CMU + 0x830
GATES = 0x1130000
DESC = 0x30041000
SOURCE = 0x30042000
DMA_CONFIG = (2 << 28) | (1 << 25) | (35 << 16) | (2 << 12) | (2 << 9) | 1
FRAME_COUNT = 64


with tempfile.TemporaryDirectory(prefix='d126-codec-') as scratch:
    destination = Path(scratch) / 'capture.wav'
    audio = ('-audiodev', f'wav,id=codec-test,path={destination},'
             'out.channels=2,out.frequency=48000',
             '-global', 'artinchip-codec.audiodev=codec-test')
    with vm_run(Path(sys.argv[1]).resolve(), BOARDS['D12P'], extra_args=audio) as vm:
        vm.write(CLOCK, GATES)
        assert vm.read(CODEC + 0x3c) == 0x800000
        vm.write(CMU + 0x400, 0x1600000)
        vm.write(CODEC + 0x24, 0x30)
        vm.write(CODEC + 0x34, 3)
        vm.write(CODEC + 0x38, 0x80)
        vm.write(CODEC + 0x60, 2)
        vm.write(CLOCK, GATES & ~(1 << 16))
        for index in range(FRAME_COUNT):
            vm.write(SOURCE + index * 4, 0xe0004000)
        for index, word in enumerate((0xa1c86688, DMA_CONFIG, 128, SOURCE,
                                     CODEC + 0x48, FRAME_COUNT * 4,
                                     0, 0xfffffffc)):
            vm.write(DESC + index * 4, word)
        vm.write(DMA, 4)
        vm.write(DMA + 0x108, DESC)
        vm.write(DMA + 0x100, 1)
        vm.step(10_000)
        assert vm.read(CODEC + 0x3c) == 0x800000
        assert vm.read(DMA + 0x11c) == FRAME_COUNT * 4
        assert not (vm.cmd('readb 0x20801080') & 1)
        vm.write(CLOCK, GATES)
        vm.step(10_000)
        remaining = vm.read(DMA + 0x11c)
        assert remaining == 0, (remaining, hex(vm.read(DMA + 0x40)),
                                hex(vm.read(CODEC + 0x3c)))
        assert vm.read(DMA + 0x40) & 4
        assert vm.cmd('readb 0x20801080') & 1
        vm.step(30_000_000)
        assert vm.read(CODEC + 0x4c) == FRAME_COUNT
        vm.write(CLOCK, GATES & ~(1 << 24))
        vm.write(CLOCK, GATES)
        assert vm.read(CODEC + 0x4c) == 0
        vm.write(DMA + 0x40, 7)
        assert not (vm.cmd('readb 0x20801080') & 1)
        vm.write(DMA, 0x10)
        vm.write(DESC + 16, CODEC + 0x4c)
        vm.write(DMA + 0x100, 1)
        vm.step(10_000)
        assert vm.read(DMA + 0x40) == 0x10
        assert vm.cmd('readb 0x20801080') & 1
        vm.write(DMA + 0x40, 0x10)
        assert not (vm.cmd('readb 0x20801080') & 1)
        vm.qmp('quit')
        assert vm.process.wait(timeout=8) == 0
    with wave.open(str(destination), 'rb') as wav:
        assert wav.getparams()[:4] == (2, 2, 48000, FRAME_COUNT)
        for left, right in struct.iter_unpack('<hh', wav.readframes(FRAME_COUNT)):
            assert abs(left - 0x4000) <= 1 and abs(right + 0x2000) <= 1
    print('PASS: DMA 35, gate, CLIC32 completion/error, reset and 64 stereo frames')


def test_d12x(bindir):
    board = ('riscv32', 'artinchip-d12x-demo68-nor')
    descriptor = 0x40001400
    source = 0x40001000
    dma_config = (2 << 25) | (1 << 24) | (14 << 16)
    bus_gates = (1 << 12) | (1 << 13)
    frames = [(index * 211 - 8192, 16384 - index * 337)
              for index in range(FRAME_COUNT)]

    with tempfile.TemporaryDirectory(prefix='d12x-codec-') as scratch:
        destination = Path(scratch) / 'capture.wav'
        audio = ('-audiodev', f'wav,id=codec-test,path={destination},'
                 'out.channels=2,out.frequency=48000',
                 '-global', 'artinchip-codec.audiodev=codec-test')
        with vm_run(bindir, board, extra_args=audio) as vm:
            vm.write(CLOCK, bus_gates | (1 << 8))
            vm.write(CMU + 0x410, bus_gates)
            vm.write(DMA, 4)
            vm.write(CODEC + 0x34, (64 << 8) | 3)
            vm.write(CODEC + 0x38, 1 << 7)
            vm.write(CODEC + 0x60, 2)
            for index, (left, right) in enumerate(frames):
                vm.write(source + index * 4,
                         ((right & 0xffff) << 16) | (left & 0xffff))
            for index, word in enumerate((dma_config, source, CODEC + 0x48,
                                          FRAME_COUNT * 4, 0, 0xfffff800)):
                vm.write(descriptor + index * 4, word)
            vm.write(DMA + 0x128, 1 << 3)
            vm.write(DMA + 0x108, descriptor)
            vm.write(DMA + 0x100, 1)
            vm.step(1_000_000)
            assert vm.read(CODEC + 0x3c) & 0xff0000 == 64 << 16
            assert vm.read(CODEC + 0x4c) == FRAME_COUNT
            assert vm.cmd('readb 0x20801080') & 1
            vm.write(CODEC + 0x24, 1 << 4)
            vm.step(30_000_000)
            vm.write(CODEC + 0x34, (64 << 8) | 7)
            vm.step(30_000_000)
            assert vm.read(CODEC + 0x4c) == FRAME_COUNT
            vm.qmp('quit')
            assert vm.process.wait(timeout=8) == 0

        with wave.open(str(destination), 'rb') as wav:
            assert wav.getparams()[:3] == (2, 2, 48000)
            captured = struct.iter_unpack('<hh', wav.readframes(FRAME_COUNT))
            for actual, expected in zip(captured, frames, strict=True):
                assert all(abs(a - e) <= 1 for a, e in zip(actual, expected)), (
                    actual, expected)
            underrun = list(struct.iter_unpack('<hh', wav.readframes(
                wav.getnframes() - FRAME_COUNT)))
            silence = next(index for index, frame in enumerate(underrun)
                           if frame == (0, 0))
            assert silence >= FRAME_COUNT
            assert len(underrun) - silence >= FRAME_COUNT
            assert all(frame == frames[-1] for frame in underrun[:silence])
            assert all(frame == (0, 0) for frame in underrun[silence:])
        print('PASS: D12x DMA 14 stereo PCM and both FIFO underrun modes')


test_d12x(Path(sys.argv[1]).resolve())
