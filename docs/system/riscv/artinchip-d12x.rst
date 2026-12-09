ArtInChip D12x Demo68 NOR (``artinchip-d12x-demo68-nor``)
=======================================================

This downstream RV32 machine models the Demo68 configuration used by
``D12x_demo68-nor_rt-thread_helloworld_defconfig`` in Luban-Lite.
It has one T-Head E907F hart, a 96-source CLIC, a 4 MHz core timer,
32 KiB of boot ROM, 32 KiB of SRAM and 8 MiB of PSRAM at ``0x40000000``.
The board wires a 480×272 parallel RGB panel with a PE13 backlight and a
GT911 at I2C0 address ``0x5d`` with reset on PA10 and interrupt on PA11.
The SDK programs its own 1024×600 touch report range.
PE13 also carries PWM0_A, and PC7 carries PWM1_B when their alternate
functions are selected. QTest checks both output waveforms at the GPIO pads.

Boot the SDK image
------------------

The NOR backend expects a 16 MiB raw burner image. The SDK's ``.img``
file is an AIC firmware container. To generate a raw image from the
already built SDK output, copy the files to a staging directory and run
the SDK's packager::

    sdk=/mnt/data/luban-lite
    images="$sdk/output/d12x_demo68-nor_rt-thread_helloworld/images"
    stage=$(mktemp -d)
    cp -a "$images/." "$stage/"
    python3 "$sdk/tools/scripts/mk_image.py" --burner \
        --config "$stage/image_cfg.json" --datadir "$stage"

For SDK image version 1.0.0, launch QEMU with::

    qemu-system-riscv32 -M artinchip-d12x-demo68-nor,boot-nor=on \
        -serial null -serial stdio \
        -drive "if=none,id=nor,format=raw,file=$stage/burner/d12x_demo68-nor_v1.0.0.bin" \
        -device w25q128,bus=qspi0,drive=nor

The fixture uses UART1 for the SPL and RT-Thread console. Use
``-serial stdio -serial null`` to display replacement ROM diagnostics
on UART0. The replacement ROM reads and validates the unsigned PBP and
SPL headers on QSPI0, stages the SPL resources in PSRAM and enters the
original SDK SPL. The vendor PBP execution path, signed and encrypted
images, and alternate boot media are outside this ROM's support.
Use ``-bios`` to supply a separate ROM when ``boot-nor`` is off.
Guest NOR writes modify the raw image. Use a copy or add
``snapshot=on`` to the NOR drive for a disposable session.

Attach a writable FAT-formatted SD image with
``-drive if=none,id=sd,format=raw,file=sd.raw`` and
``-device sd-card,bus=sdmc1,drive=sd``. The SDK mounts it at ``/sdcard``
after card discovery. For CAN traffic between QEMU devices, create a
bus with ``-object can-bus,id=demo-can`` and pass
``canbus0=demo-can`` in the machine options. The board also exposes
``canbus1``.

Validation and coverage
-----------------------

The stock SDK image reaches the RT-Thread ``aic />`` prompt from NOR.
The functional suite checks SPL FIT verification, DMA memory copies,
CAN0 loopback, temperature sampling, RGB scanout, NOR file persistence
across a cold boot, and SDMC1 reads and writes verified against host files.
The display check requires ``--enable-artinchip-ve-jpeg`` and libjpeg.
The SD card check requires mtools. From the QEMU build directory run::

    QEMU_TEST_D12X_NOR="$stage/burner/d12x_demo68-nor_v1.0.0.bin" \
        ./run ./pyvenv/bin/meson test --print-errorlogs \
        func-riscv32-artinchip_d12x qtest-riscv32/artinchip-d12x-test

The SoC also maps UART0–3, QSPI0/1, SDMC0/1, XSPI, GPIO, I2C0/1,
CAN0/1, PWM, ADCIM, GPAI, RTP, TSEN, CIR, codec/DMIC, GE, VE, DCE, MTOP, GTC,
SID, WDT and WRI. Device-level coverage includes DMA and MTOP accounting,
VE clock/reset, GT911 I2C and GPIO interrupts, watchdog reset and THS v2.0
sampling. The DCE QTest checks CRC-32 and SUM, tail padding, address errors,
and completion interrupts. DCE operations complete synchronously in QEMU.
CIR QTest injects an infrared envelope at PC6 and observes carrier output
on PC7. CIR receiver noise filtering and hardware FIFO behavior have yet
to be compared with silicon or an SDK infrared workload.
The display engine applies the SDK-programmed color correction matrix
and Gamma lookup tables to composed RGB pixels. The RGB output QTest
checks the signed matrix offsets, clamping, and Gamma interpolation.
Alternate pad functions, analog behavior, power modes, display dithering,
and codec/DMIC operation with SDK workloads remain partial or unverified.
AXICFG v1.1 exposes read and write configuration for the CPU, AHB bridge,
DE, GE and VE. Bus arbitration timing, AHBCFG and SPI encryption are
outside the current model.

Hardware references
-------------------

* `D12x user manual <https://aicdoc.artinchip.com/topics/product/d12xUserManual.html>`__
* `D12x datasheet <https://aicdoc.artinchip.com/out/downloads/D12x_Datasheet_EN.pdf>`__
* `DCE register reference <https://aicdoc.artinchip.com/topics/ic/dce/dce-register.html>`__
* `CIR register reference <https://aicdoc.artinchip.com/topics/ic/cir/cir-register.html>`__
* `Display engine register reference <https://aicdoc.artinchip.com/topics/ic/de/de-register_2-1.html>`__
* `Demo68 reference board <https://aicdoc.artinchip.com/topics/product/d12x-demo-v1.html>`__
* `Demo68 schematic <https://aicdoc.artinchip.com/out/downloads/D12x-DEMO-V1-0.pdf>`__
