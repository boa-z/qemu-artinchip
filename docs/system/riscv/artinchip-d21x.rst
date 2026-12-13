ArtInChip D213ECV-DEMO-V4-0 (``artinchip-d21x-d213ecv-demo``)
=============================================================

The machine models one RV64 T-Head C906 hart and 128 MiB of DDR3 at
``0x40000000``. The hart resets at ``0x00000000``. QEMU installs a reset
vector that enters a firmware image or an M-mode program and passes the hart
ID and DTB address in ``a0`` and ``a1``. The vector is a direct-boot entry
point. With ``boot-nand=on`` the machine instead uses a functional Boot ROM
replacement to load SPL from QSPI0 CS0 at reset. Both modes supply DDR
immediately; neither runs the vendor DDR training program.

The `D213ECV-DEMO-V4-0 board
<https://aicdoc.artinchip.com/topics/product/d213ecV4.html>`_ is supported
by both Luban and Luban-Lite. The Luban Linux board configuration is
``d211_demo128_nand_defconfig``.

Build and test
--------------

Configure from a separate build directory with the host dependencies listed
in the QEMU build documentation. The bare-metal test additionally uses
``riscv64-unknown-elf-gcc`` and ``riscv64-unknown-elf-objcopy``.
Install the host libjpeg development package to enable VE JPEG codecs.
Use ``--enable-artinchip-ve-jpeg`` when the build must include them.
Install the host libavcodec and libavutil development packages to enable
the optional VE H.264 decoder. Use ``--disable-artinchip-ve-avc`` to omit it.
Install the host GMP development package to enable CE RSA operations.
Use ``--target-list=riscv32-softmmu,riscv64-softmmu`` to build both
the D13x and D21x system emulators from the same source tree.

.. code-block:: sh

  mkdir build-d213
  cd build-d213
  ../configure --target-list=riscv64-softmmu
  ninja qemu-system-riscv64 tests/qtest/artinchip-d21x-test
  ./qemu-system-riscv64 -machine help
  ./run ./pyvenv/bin/meson test --no-rebuild \
    qtest-riscv64/artinchip-d21x-test func-riscv64-artinchip_d21x

The functional test compiles ``tests/functional/riscv64/artinchip_d21x.S``
and boots it as ELF, raw firmware, and SPL from a synthetic NAND image.
The NAND tests check the SPL handoff arguments, an inactive machine timer
at SPL entry, loading again after system reset, and rejection of a corrupt
AICP page table. The firmware checks
SRAM, double-precision
arithmetic, a machine timer trap, a UART0 interrupt and C906 Sv39 MAEE
translation with MXSTATUS.MAEE enabled and disabled. It also checks the
C906 MXSTATUS.MM reset value, misaligned scalar RAM access, and alignment
traps with MM disabled or for MMIO.
The board defaults MXSTATUS.MAEE to 1 at reset, matching the public
openC906 RTL and the behavior required by the stock D213 Linux NAND image.
See :ref:`artinchip-c9xx-cpu` for tests that run on ``virt`` and for the
openC906 references used to audit the CPU model.

The dual-target regression passed 11 suites, including 46 D213 and 10
Demo88 QTest cases, both board functional suites, and the E907 and
OpenSBI tests. The D213 QTest and functional suites also pass in an
ASan/UBSan build with leak checking disabled.

Direct firmware and RT-Thread
-----------------------------

``-kernel`` accepts a bare-metal ELF or raw binary when used without
``-bios`` and ``-dtb``. A raw binary loads at ``0x40000000``. Every ELF load
segment must fit in mapped memory and its entry point must be executable.
The same direct entry is available using ``-bios <file>`` with no kernel.
The generic loader can also place segments in SRAM or DDR.

The D213 minimal RT-Thread 5.4.0 ELF reaches MSH using the UART0 serial
backend. ``version``, ``ps`` and ``free`` exercise the console, scheduler
and heap on the existing firmware build.

.. code-block:: sh

  ./qemu-system-riscv64 -M artinchip-d21x-d213ecv-demo -display none \
    -serial stdio -monitor none \
    -bios /home/boa/Documents/d213-rtthread-firmware/out/minimal/rtthread.elf

The Luban-Lite 1.3.3 SDK snapshot ``90a740fe9c1b`` was tested with the
``d21x_demo128-nand_rt-thread_helloworld`` build. Load its
``images/d21x.elf`` directly using the same command. It
reads the board DDR capacity from SID and prints the Luban-Lite 1.3.3
banner, proceeds through touch, audio codec and CAN initialization,
allocates ``fb0`` and reaches the ``aic />`` MSH prompt without changes
to the guest. ``version``, ``ps`` and ``free`` complete in the stock
firmware. The firmware reports a power-on reset, then initializes the
1024×600 LVDS panel. ``test_fb -r`` completes 100 VSync waits and
``test_fb -b`` produces color bars that can be captured with QMP
``screendump``. Guest-observed frame timing differs from the panel's
nominal 60 Hz.

With an OOB-interleaved burner image derived from the same SDK build,
the ELF reads W25N01GV NAND through QSPI DMA, finishes the first-boot
NFTL FAT remap and reaches MSH. With libjpeg available at build time,
the official MPP stack decodes the JPEG startup animation with VE,
converts it with GE and presents it on DE. QMP screenshots confirm
the 1024×600 startup animation and the subsequent LVGL home screen
with PNG assets. The stock touch driver reports GT911 with a 1024×600
range. QMP clicks open the instrument panel and the video demo, which
shows decoded frames from the SDK's MJPEG clip.
The test enters at the ELF entry point and has no ROM or SPL stage.

For the stock NAND tinySPL boot, distinguish a slow first-boot NFTL
scan from a stalled device with ``-trace enable=blk_co_preadv,file=nftl.log``.
Start both runs from the same raw image using ``snapshot=on`` and compare
the offsets of complete 2112-byte page reads in sequence. An ordinary
run reached MSH after 37,098 page reads in 106.5 s. In a 900 s ASan/UBSan
observation all 9,549 page offsets matched that prefix, while serial still
showed ``NFTL remap FATFS start``. Guest PC samples decoded against the
matching SDK ELF included the tick handler, QSPI transfer polling and DMA
status reads. There was ongoing media progress within that window. The
instrumented boot has yet to demonstrate completion.

The SDK's ``pic_test`` can exercise JPEG downscaling. Enable
``CONFIG_AIC_MPP_VE_TEST=y`` in a separate SDK build of the Demo128
RT-Thread configuration. Put a baseline JPEG on an SD image, attach
it to ``sdmc1`` and run ``pic_test -i /sdcard/night.jpg -s 1`` from MSH.
With the SDK's 1024 by 600 ``1024x600_night.jpg``, scale values ``1``,
``2`` and ``3`` produced 512 by 300, 256 by 150 and 128 by 75 output.
The same command with ``-r 90`` or ``-r 270`` and ``-s 1`` produced 300
by 512 rotated output. ``-r 180`` preserved the original dimensions.
``-l 1`` and ``-l 2`` exercised horizontal and vertical mirroring.
The same build enables ``jpeg_encode_test``. Put a 176 by 144 packed
planar YUV420 input file on the SD image and run::

  jpeg_encode_test -i /sdcard/input.yuv -o /sdcard/encoded.jpg

The SDK writes the JPEG headers and submits the source planes, tables and
output range to VE. This command produced a 2051-byte JPEG from a synthetic
horizontal luma ramp at the default quality of 90. Independent decoding
confirmed the dimensions and reproduced the input luma values. The original
Demo128 firmware leaves the VE test commands disabled.

For a headless run, add ``-qmp unix:d213.qmp,server=on,wait=off`` to
capture the display or inject touch. After ``qmp_capabilities``, use
``screendump`` with a ``filename`` argument. The following two
``input-send-event`` requests press and release the dashboard icon at
approximately (147, 184) on the LVGL home screen. Send release after the
guest has had time to process the press.

.. code-block:: json

  {"execute":"input-send-event","arguments":{"events":[
    {"type":"abs","data":{"axis":"x","value":4704}},
    {"type":"abs","data":{"axis":"y","value":10103}},
    {"type":"btn","data":{"button":"left","down":true}}
  ]}}
  {"execute":"input-send-event","arguments":{"events":[
    {"type":"btn","data":{"button":"left","down":false}}
  ]}}

Attach an SD card backed by a raw disk image on the board's SDMC1 bus::

  -drive if=none,format=raw,id=card,file=sd.raw \
  -device sd-card,bus=sdmc1,drive=card

To exercise the stock H.264 player with multiple references and weighted
prediction, generate CAVLC and CABAC clips with FFmpeg and libx264::

  x264_options=ref=4:bframes=0:slices=1:weightp=2:keyint=60:scenecut=0
  for cabac in 0 1; do
      ffmpeg -f lavfi -i testsrc2=size=176x144:rate=12 -pix_fmt yuv420p \
        -frames:v 32 -c:v libx264 -preset slow \
        -x264-params "$x264_options:cabac=$cabac" "refs-$cabac.mp4"
  done

Copy the clips to the SD card and run ``player_demo -i /sdcard/refs-0.mp4``
and ``player_demo -i /sdcard/refs-1.mp4`` from MSH. Enable the
``artinchip_ve_avc_finish`` trace event to check each job's macroblock count
and locate the NV12 surface for a QMP ``pmemsave`` while the player still
owns the decoded frame.

For audio playback, record 48 kHz stereo PCM from the codec with
``-audio driver=wav,path=d213.wav,out.frequency=48000,timer-period=1000``.
A 1 ms backend service interval lets the guest DMA refill the codec's
128-entry FIFO as the backend drains it. Quit QEMU through QMP or the
monitor to finalize the file. The stock Demo128 firmware mounts a FAT
SD card at ``/sdcard``. ``audio_player_demo -i /sdcard/tone.wav`` played
a three-second stereo 16-bit PCM fixture at 48 kHz. Its entire PCM
payload appeared byte-for-byte in the recorded WAV, alongside silence
from the guest mixer.

OpenSBI and Linux
-----------------

Use ``-bios default`` or supply a generic OpenSBI ``fw_dynamic.bin``.
With a firmware and kernel specified, QEMU passes the kernel entry in
the OpenSBI dynamic information structure. By default the generated DTB
describes the CPU, DDR, CLINT, PLIC, RTC and UARTs. ``-dtb`` selects a supplied
tree whose enabled devices must match the emulated machine. It is possible
to export the generated tree with ``-machine artinchip-d21x-d213ecv-demo,dumpdtb=board.dtb``.

The locally available Linux 6.18.7 baseline kernel has initramfs support.
The following uses the existing D213 Buildroot BusyBox and its dynamic
loader to build a small initramfs. At the shell, ``uname -m`` reports
``riscv64``.

.. code-block:: sh

  linux_sdk=/home/boa/Documents/artinchip-linux
  root="$linux_sdk/output/d213ecv-demo128-nand-linux618/target"
  (cd "$root" && find bin lib -print0 | cpio --quiet --null -o -H newc) \
    | gzip -1 > busybox.cpio.gz
  ./qemu-system-riscv64 -M artinchip-d21x-d213ecv-demo -display none \
    -serial stdio -monitor none \
    -bios /usr/share/qemu/opensbi-riscv64-generic-fw_dynamic.bin \
    -kernel "$linux_sdk/artifacts/baseline/Image" \
    -initrd busybox.cpio.gz -append 'console=ttyS0 earlycon rdinit=/bin/sh'

The D213-specific Linux 6.18.52 build registers the ArtInChip RTC as ``rtc0``
using the generated DTB and reaches root mounting. Use the NAND procedure
below to boot its matching root filesystem. This build lacks initramfs support.

Luban D211 Linux 5.10
~~~~~~~~~~~~~~~~~~~~~

The Luban SDK 1.3.2 snapshot ``42fe3bc9e26f`` with the
``d211_demo128_nand`` configuration boots the unmodified Linux 5.10.44
``Image`` through OpenSBI. The C906 MAEE translation mode handles the
kernel's vendor page attributes. The QEMU-generated DTB lets the kernel
register ``rtc0``. Use the storage configuration below to attach the
``ubiroot`` MTD partition. This kernel build has initramfs support disabled.

.. code-block:: sh

  luban=/home/boa/Documents/luban-d211/output/d211_demo128_nand
  root_args='console=ttyS0,115200 earlycon ubi.mtd=ubiroot'
  root_args="$root_args root=ubi0:rootfs rootfstype=ubifs panic=-1"
  ./qemu-system-riscv64 -M artinchip-d21x-d213ecv-demo -display none \
    -serial stdio -monitor none \
    -bios /usr/share/qemu/opensbi-riscv64-generic-fw_dynamic.bin \
    -kernel "$luban/images/Image" -append "$root_args"

The build's own OpenSBI ELF loads at ``0x47fe0000``. A local uImage wrapper
sets the kernel load address to ``0x40000000``, as specified by the build's
``kernel.its``. With the supplied ``u-boot.dtb`` this combination reaches
Linux and initializes SYSCFG, ADCIM, and SID. The ADCIM calibration loop
completes without a timeout, the framebuffer driver registers ``/dev/fb0``,
and the SPI NAND driver identifies the W25N01GV. QMP ``screendump`` reports
a 1024 by 600 surface during this boot. The captured surface is black.
The original DTB passes GMAC and crypto-engine probe and attaches the
``ubiroot`` UBI partition. With GMP available at build time, the crypto
engine completes the RSA operation used during regulatory X.509
certificate loading.

.. code-block:: sh

  "$luban/host/bin/mkimage" -A riscv -O linux -T kernel -C none \
    -a 0x40000000 -e 0x40000000 -n 'Luban D211 Linux 5.10' \
    -d "$luban/images/Image" luban-d211-510.uImage
  ./qemu-system-riscv64 -M artinchip-d21x-d213ecv-demo -display none \
    -serial stdio -monitor none -bios "$luban/images/fw_dynamic.elf" \
    -kernel luban-d211-510.uImage -dtb "$luban/images/u-boot.dtb" \
    -append "$root_args"

For a test with the Luban OpenSBI and supported devices, copy the vendor
DTB and disable the other SoC nodes. Use the resulting file for ``-dtb`` in
the preceding command. SYSCFG and RTC then probe successfully and the
kernel reaches UBI attachment.

.. code-block:: sh

  cp "$luban/images/u-boot.dtb" luban-d211-modeled.dtb
  for node in $(fdtget -l luban-d211-modeled.dtb /soc); do
    case "$node" in
      clint@24000000|interrupt-controller@20000000|clock@18020000|reset@18020004|\
      rtc@19030000|syscfg@18000000|adcim@19250000|pinctrl@18700000|\
      serial@1871[0-7]000|dma-controller@10000000|spi@10400000|sid@19010000) ;;
      *) fdtput -t s luban-d211-modeled.dtb "/soc/$node" status disabled ;;
    esac
  done

To exercise Ethernet with the original board topology, use the vendor
DTB with the NAND setup below. The tested kernel and root filesystem
were built from the SDK without guest driver changes. BusyBox configured ``eth0``
and exchanged ARP and three ICMP echo packets with a host peer using
the socket backend. The kernel identified the RTL8201F at address 1
and reported a 100 Mbps full-duplex RMII link. Some SPI NAND DMA reads
timed out and succeeded on retry during this run.

For a QEMU build with libslirp, select the board NIC with
``-nic user,model=artinchip-gmac``. For TAP use
``-nic tap,model=artinchip-gmac,ifname=tap0,script=no,downscript=no``
with a host-configured TAP interface. The observed integration used
``-nic socket,fd=FD,model=artinchip-gmac`` with an inherited bidirectional
stream socket. QEMU prefixes each Ethernet frame on that socket with
its 32-bit big-endian length.

Luban-Lite SPI NAND cold boot
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The same Luban-Lite 1.3.3 Demo128 NAND build boots its unmodified full
tinySPL and RT-Thread from the SDK burner image. The functional ROM sets
``mtimecmp`` to all ones before SPL entry. This provides a quiescent
machine timer while SPL enables interrupts and initializes its drivers.
It is a ROM handoff choice and the silicon CLINT reset value remains
unverified. SPL verifies the OS FIT CRC, RT-Thread mounts ``/rodata`` and
``/data``, and the first boot finishes the NFTL FAT remap. A file written
to ``/data`` was recovered after unmounting and restarting QEMU from the
same backing image. Allow a few minutes for the first boot to reach MSH.
The stock startup animation and LVGL home screen render at 1024×600
after cold boot. A QMP click through the emulated GT911 opens the
instrument panel, and an attached SD card mounts at ``/sdcard``.
With the optional libavcodec backend, the stock player completed all
504 H.264 jobs in the SDK's ``cartoon.mp4`` from that card. The final
1008×576 NV12 frame matched all 870912 bytes of the host decode.
The retest with independent GE luma and chroma sampling and packed YUV
scanout recorded 311 successful GE jobs. The GT911 click and the
dashboard capture were also retested on a NAND cold boot.
For the WAV check, allow the startup animation to finish before running
``audio_player_demo``. After waiting about 16 seconds from SD initialization,
the cold-boot run produced the entire 576000-byte fixture in the WAV
backend. Playback started immediately after SD initialization produced
gaps in repeated runs. A trace of 230721 stereo frames written to codec
``TX_DATA`` matched the resulting WAV sample for sample, including the
gaps. The RT-Thread audio framework programs a 2048-byte DMA period and
zero-fills a period when its replay queue is empty. The observations
locate the silence ahead of the codec. The scheduling conditions that
cause the replay queue to run dry during startup remain to be measured.

Generate the burner from a scratch copy of the SDK build output. The
SDK's ``-i`` extraction path at this revision can fail when decoding the
binary metadata in the upgrade container. Use ``-d`` for the Demo128
build directory. The burner was checked against the original AIC.FW
container: the SPL, redundant environment, OS, read-only assets and
writable data partition payloads match byte for byte.

.. code-block:: sh

  sdk=/home/boa/Documents/luban-lite
  build="$sdk/output/d21x_demo128-nand_rt-thread_helloworld"
  scratch=$(mktemp -d)
  mkdir -p "$scratch/images" "$scratch/built"
  cp -a "$build/images/." "$scratch/images/"
  PYTHONDONTWRITEBYTECODE=1 PATH="$sdk/tools/scripts:$PATH" \
    python3 "$sdk/tools/scripts/mk_image.py" \
    -d "$scratch/images" -o "$scratch/built" -b

  burner="$scratch/built/burner/d21x_demo128_nand_page_2k_block_128k_v1.0.0.bin"
  python3 - "$burner" "$scratch/nand.raw" <<'PY'
  import sys

  with open(sys.argv[1], 'rb') as burner, open(sys.argv[2], 'xb') as nand:
      for _ in range(65536):
          page = burner.read(2048)
          if len(page) != 2048:
              raise ValueError('truncated NAND image')
          nand.write(page + b'\xff' * 64)
      if burner.read(1):
          raise ValueError('unexpected trailing data in burner image')
  PY

  ./qemu-system-riscv64 -M artinchip-d21x-d213ecv-demo,boot-nand=on \
    -display none -audio driver=none -nic none -serial stdio -monitor none \
    -drive if=none,id=nand,format=raw,file="$scratch/nand.raw" \
    -device w25n01gv,bus=qspi0,drive=nand

At MSH, use ``ls /rodata`` and ``ls /data`` to check the mounts. To
verify persistence, run ``echo d213-nand-persistence /data/qemu-check.txt``
and ``umount /data``, stop QEMU, and boot from the same image again.
``cat /data/qemu-check.txt`` should print the marker. Add ``snapshot=on``
to the NAND drive for a disposable run.

Luban SPI NAND cold boot
~~~~~~~~~~~~~~~~~~~~~~~~

The Luban SDK ``d211_demo128_nand`` build at ``42fe3bc9e26f`` boots from
SPI NAND without changing its SPL, U-Boot, OpenSBI, Linux, or DTB. The
replacement ROM reads the SDK's AICP page table at NAND page zero,
validates the page and unsigned AIC image checksums, and starts the
embedded SPL in M-mode. SPL reads the U-Boot FIT over the emulated SPI
controller and hands off to OpenSBI and U-Boot. U-Boot reads the kernel FIT
from NAND; Linux 5.10.44 mounts UBIFS and reaches the console shell.

Generate the SDK's burner image in a scratch directory. The SDK needs its
usual image packaging dependencies and the host tools from the build.
If the SDK checkout moved since the build, update absolute symlinks in the
scratch copy to point into the current checkout before packaging.
Do not pass an ``AIC.FW`` upgrade container to the NAND device: it is not
a flash dump and contains packaging metadata and a UBIFS payload rather
than the on-media UBI image.

.. code-block:: sh

  sdk=/home/boa/Documents/luban-d211
  build="$sdk/output/d211_demo128_nand"
  host="$build/host"
  scratch=$(mktemp -d)
  mkdir -p "$scratch/images/burner"
  cp -a "$build/images/." "$scratch/images/"
  PYTHONDONTWRITEBYTECODE=1 PATH="$host/bin:$host/sbin:$PATH" \
    LD_LIBRARY_PATH="$host/lib" "$host/bin/python3" "$sdk/tools/scripts/mk_image.py" \
    -d "$scratch/images" -o "$scratch" -b

  python3 - "$scratch"/burner/d211_demo128_nand_page_2k_block_128k_v1.0.0.bin \
    "$scratch/nand.raw" <<'PY'
  import sys

  with open(sys.argv[1], 'rb') as burner, open(sys.argv[2], 'xb') as nand:
      for _ in range(65536):
          page = burner.read(2048)
          if len(page) != 2048:
              raise ValueError('truncated NAND image')
          nand.write(page + b'\xff' * 64)
      if burner.read(2049) not in (b'', b'\xff' * 2048):
          raise ValueError('unexpected trailing data in burner image')
  PY

  ./qemu-system-riscv64 -M artinchip-d21x-d213ecv-demo,boot-nand=on \
    -display none -serial stdio -monitor none \
    -drive if=none,id=nand,format=raw,file="$scratch/nand.raw",snapshot=on \
    -device w25n01gv,bus=qspi0,drive=nand

Remove ``snapshot=on`` to permit changes to persist on the NAND backing
image. A file written to UBIFS and synchronized from the stock Linux shell
was recovered after restarting QEMU from the same image. The stock U-Boot
also writes its Falcon handoff data and saves the redundant NAND
environment, allowing SPL to boot Linux via OpenSBI on a subsequent cold
boot. Cold boot does not use ``-bios``, ``-kernel``, or ``-dtb``.
The functional ROM consumes only an unsigned, unencrypted AIC v1 image;
it skips the nested image's vendor PBP and supplies ready DDR. It does not
reproduce silicon strap or eFuse selection, bad-block fallback search,
secure boot, alternate media, USB recovery, or DDR controller/PHY training.
A missing or invalid boot medium leaves the CPU parked in the reset ROM.
The DMA engine services up to 4 KiB per virtual timer callback while
checking the peripheral request at each beat. This avoids rescheduling
once per FIFO depth when QSPI can replenish the FIFO immediately. In a
Falcon cold-boot comparison, the stock Linux driver reported two DDMA
timeouts with the previous 64-byte budget and none with the 4 KiB budget.
A separate cold boot from the initial burner image reached the shell
through U-Boot without a reported QSPI or DDMA timeout. The graphics
retest confirmed Linux 5.10.44 and a read/write UBIFS root at the shell.
The pre-UDC model also reached the shell, with an ADB startup store
access fault at the USB device endpoint interrupt mask (``0x20c``).

The stock Luban device tree enables USB host on port 1. To test USB storage
with that image, use a writable FAT disk image and add::

  -drive if=none,id=usb,format=raw,file=usb.raw \
  -device usb-storage,bus=usb-bus.1,port=1,drive=usb

From the Luban Linux shell, mount the disk and verify a write::

  mkdir -p /tmp/qemuusb
  mount -t vfat /dev/sda /tmp/qemuusb
  echo d213-usb-guest-marker > /tmp/qemuusb/GUEST.TXT
  umount /tmp/qemuusb

After stopping QEMU, ``mtype -i usb.raw ::GUEST.TXT`` reads the marker
from the host backing file. This verifies USB1 high-speed enumeration,
bulk I/O and filesystem persistence. The stock Linux tree configures
USB0 as a device.

Executable NAND boot ROM
~~~~~~~~~~~~~~~~~~~~~~~~

The optional guest ROM runs at reset address zero on the C906. It reads the
W25N01GV through QSPI0 in programmed I/O mode. Build the two RV64 binaries
from the QEMU checkout with the RISC-V bare-metal toolchain::

  work=$(mktemp -d)
  make -C roms/artinchip BUILD_DIR="$work" \
      "$work/artinchip-d21x-nand-rom.bin" \
      "$work/artinchip-d21x-nand-pbp-rom.bin"
  qemu-system-riscv64 -M artinchip-d21x-d213ecv-demo,boot-nand=on \
      -bios "$work/artinchip-d21x-nand-rom.bin" \
      -display none -serial stdio -monitor none \
      -drive if=none,id=nand,format=raw,snapshot=on,file=nand.raw \
      -device w25n01gv,bus=qspi0,drive=nand

The ``nand`` profile uses the board's ready DDR. It stages the AICP image in
the top 512 KiB of DDR and requires the SPL destination to end before that
scratch area. It checks the selected NAND blocks, page count and checksums,
unsigned AIC headers, SPL load range, entry and private data. It copies the
SPL to its requested address and passes boot source ``0x45`` and its private
data pointer. The first physical NAND page must contain the AICP table.
This profile supports word-aligned images. It has no secondary-slot search.

The functional tests exercise an SPL reset and restart, a marked bad block
and a table whose first entry points at a different row despite a valid
checksum. Both D21x ROM paths read the table at row zero and verify its
self-reference, as emitted by the SDK's ``img_gen_page_table``. The guest
ROM tests also cover a bad page checksum with an intact AICP table.
Two malformed PBP images
have valid checksums but locate the inner header four bytes before the end
of the last NAND page or outside the SRAM staging area. Both produce the
invalid-image diagnostic on the guest UART.

With ``artinchip-d21x-nand-pbp-rom.bin``, the ROM stages the outer image at
``0x103000`` in SRAM and executes its legacy PBP. The PBP receives the boot
source, private data address and byte count in ``a0``, ``a1`` and ``a2``.
The ROM supplies the QSPI0 index and the four-byte magic comparison for the
callback table selected by these SDK images. Both stock PBPs print their
banner and ``SPINAND``, then request the unresolved ROM service at ``0x5ea``.
The diagnostic ROM prints that address and parks. Disassembly shows that
the caller tests the return value when choosing the CE clock divider. The
input to that decision and side effects require board measurements. This
path currently stops before DDR training. The independent ``boot-pbp=on``
host diagnostic reaches the first commanded PHY training wait. A PC past a
callback on that path does not establish that the ROM service ran correctly.

Pass the binary path to ``-bios`` with ``boot-nand=on``. Omitting the path
selects the existing host boot model. In direct boot mode, ``-bios`` keeps
its firmware-loading behavior. Neither guest ROM profile supplies PHY
training results or implements secure boot.

Stock NAND regression
~~~~~~~~~~~~~~~~~~~~~

Add ``boot-pbp=on`` to the machine options in either NAND command to run the
original legacy PBP from SRAM. This diagnostic mode validates the AICP and
AIC checksums before staging the AIC header, PBP and private data. The reset
vector passes the SPI NAND boot parameter and the private data address and
length. The DDR controller and PHY have separate CMU APB clock and reset
controls. The controller implements ``SWCTL``/``SWSTAT`` and readback for
the configuration and five port register sets used by PBP. The PHY
implements configuration readback for the DDR3 and lane setup before
training, including the cold probe at ``0x185001e4``. The diagnostic Boot
ROM implements the legacy image magic comparison callback at ``0x09d2``.
It compares four bytes at the supplied address and returns zero for a match
or minus one for a mismatch. The native PBP still waits for ``PGSR0.IDONE``.
DFI and PHY training completion and the remaining Boot ROM callbacks are
pending.

Both stock PBPs issue ``PIR=0x7f3`` and wait for PHY completion before
committing ``DFIMISC[0]`` through ``SWCTL``. They then clear that bit and
issue ``PIR=0xf001``. In debugger experiments, errors in the final
``PGSR0[27:20]`` read led both PBPs to inspect the two lane status words,
restore refresh and return a training failure. The Linux PBP returned to
its caller. The RT-Thread PBP reset the DDR logic and issued its first PIR
request again. An error seen only in the first completion did not trigger
that check. The experiments substituted runtime status reads. Hardware
completion timing, error retention and calibration values remain to be
verified on a board.

For a hardware comparison, preserve the unmodified PBP and capture the
PHY status at the end of each PIR operation, before the next PIR write.
Record ``PGSR0``, both lane status words and LCDLR values, raw ZQ results,
and the controller's ``DFIMISC`` and ``SWSTAT`` around each commit. On
an RT-Thread retry, capture the same values before and after the PHY
reset to determine which fields are cleared and which are retained.

D213 hardware capture task
~~~~~~~~~~~~~~~~~~~~~~~~~~

Use a D213ECV-DEMO-V4-0, the original NAND and a JTAG GDB server. Record
the board revision, package, memory part, boot switches, RAM clock and SDK
image SHA-256. Check the PBP hash before using these instruction addresses.
The validated SDK files and SHA-256 values are::

  Luban target/d211/common/d211.pbp
  50c656598e612c7145fb791ef59857a701dfb1f948686fe6b23d219038fa4fd9
  Luban-Lite bsp/artinchip/sys/d21x/d21x.pbp
  f8968ab576f10b296848da792a73929794aece2fe3261e87dbd8aae0fa1cc9e1

Connect the probe, reset and halt before the PBP runs using the probe's
normal reset-halt sequence. In GDB from the QEMU source root, for example::

  set architecture riscv:rv64
  target remote localhost:3333
  source scripts/artinchip-d21x-ddr.gdb
  set logging file d213-linux-ddr.log
  set logging enabled on
  d21x-ddr-linux

Use ``d21x-ddr-rtthread`` for Luban-Lite and a separate log. The script
uses one temporary hardware instruction breakpoint at a time. It captures
the first PIR request, its completion, the committed controller normal state,
the second PIR request and its completion. At both completion points it
also reads the ZQ and lane registers, before the software adjusts delays.
The final stop leaves the CPU halted. If a wait does not end, interrupt it
and use ``d21x-handshake``. Read the lane registers only while the PHY APB
clock is active. Debug halts can alter timing; use hardware trace if latency
or ordering within a polling loop matters.

For the ROM interface, record the ten date bytes at ``0x60``. In a separate
cold boot on the matched PBP, run ``d21x-clock-result 0x105eb6`` (Linux)
or ``d21x-clock-result 0x105f4e`` (RT-Thread) before the clock query. The
command stops at the return site and prints the low 32 bits of ``a0``
alongside the ROM date bytes. The selected callback entry is ``0x630`` on ROM
dates ``2023-02-27`` and ``2022-05-23``, or ``0x5ea`` in the PBP's other
table. Trace the callback's reads on a second boot to establish what selects
the result. Capture the two calibration word queries at ``0x10392a`` and,
if reached, ``0x10393c``. For a naturally occurring failure, capture the
late PGSR0 and lane status, then the same registers after the RT-Thread
retry releases PHY reset. No eFuse programming or NAND writes are required
for these captures.

Supply the OOB-interleaved images from the preceding procedures to run
the stock firmware tests. Separate tests check entry into both vendor PBPs
and boot from reset through SPL to the guest shell. The RT-Thread test
reads the read-only filesystem and writes
and reads a file on ``/data``. The Linux test checks that the root
filesystem is mounted read/write from UBIFS. The tests use temporary
snapshots so the supplied NAND files can be reused.

.. code-block:: sh

  cd build-d213
  QEMU_TEST_D213_RTTHREAD_NAND=/path/to/rtthread/nand.raw \
    QEMU_TEST_D213_LINUX_NAND=/path/to/linux/nand.raw \
    ./run ./pyvenv/bin/meson test --no-rebuild func-riscv64-artinchip_d21x

Each stock test skips when its image variable is unset.

USB0 device mode
----------------

SYSCFG ``USB0_CFG`` bit 0 selects the route for USB0. The reset value
selects device mode. Clearing the bit enables the USB0 host controllers
when the host clock is enabled. USB1 stays in host mode.

An emulated USB host can connect to the UDC through a QEMU USB device.
For a loopback between USB0 and USB1 on the D213 board, add::

  -device artinchip-usb-gadget,bus=usb-bus.1,port=1,udc=/machine/soc/udc

The UDC and PHY clocks, role bit and guest soft-disconnect bit control
attachment.
USB requests reach the guest driver as endpoint tokens. The device
descriptors and class protocol come from the guest gadget stack.
Transfer modes include endpoint buffer DMA and programmed FIFO access.
The model covers EP0 control, four pairs of bulk endpoints and interrupt
IN transfers. Each DMA packet must fit in one memory region. QTest covers
multi-packet bulk IN, bulk OUT, periodic interrupt IN and an OUT packet
that crosses the end of SRAM. The D21x USB
register manual marks ``USB_DEV_CONF[26:23]`` reserved and describes the
endpoint DMA registers as buffer addresses. The Luban header names bit
23 as a descriptor DMA enable but the driver uses buffer DMA. A D21x
descriptor format remains unverified. Isochronous transfers, OTG negotiation
and physical USB host export remain open. Live migration with the optional
bridge is disabled.

The stock Luban 5.10.44 NAND image reaches the shell and registers
``10200000.udc``. The startup script can report ``-ENODEV`` if it binds
the gadget before ``adbd`` has supplied the FunctionFS descriptors.
Retrying the gadget bind from the shell reaches ``aic_core_hw_init1()``.
A runtime instruction trace of the stock NAND kernel shows a word store
of ``0x204`` at UDC offset ``0x2``. The two operands are reversed for the
``USBDEVFUNC`` soft-disconnect write, which uses offset ``0x204`` and
value ``0x2``. The misaligned store raises an access fault.
The stock image remains unattached in the loopback test. A separate
Luban build with the arguments corrected enumerates the FunctionFS
gadget as ``18d1:4e26`` on USB1. The UDC preserves the EP0 OUT enable
across a USB bus reset so an already queued SETUP request remains armed.
QTest covers a SETUP buffer armed before reset and exercises control and
bulk traffic through the emulated USB1 EHCI controller. In the corrected
Luban build, an ADB client running in the guest selected the USB transport
with ``adb -d`` and received the output of a shell command over the loopback.
With CDC Ethernet host modules built from the same SDK, the ECM gadget
also completes bidirectional ICMP over the loopback. Toggling the gadget
network interface leaves the host carrier up on a build that rejects
interrupt IN. With interrupt IN enabled, the host sees carrier down and
back up through the ECM notifications.

UART DMA
--------

The stock Luban 5.10.44 NAND image can use UART4 through a socket backend.
Replace ``-serial stdio`` in the NAND cold-boot command with the following
options to keep UART0 as the console and connect UART4 to the socket::

  -serial stdio -serial null -serial null -serial null \
  -serial unix:/tmp/d213-uart4.sock,server=on,wait=off \
  -trace enable=artinchip_dma_task_done

Connect a host client to the socket. In the Linux shell, configure
``stty -F /dev/ttyS4 115200 raw -echo`` and write a test string to
``/dev/ttyS4``. In the reverse direction, run
``dd if=/dev/ttyS4 of=/tmp/uart-rx bs=1 count=96``, send 96 bytes from the
host and compare the received file. The stock driver transferred 9 TX bytes
and 96 RX bytes with matching payloads. The DMA trace showed port 20 as
the destination for TX and the source for RX.

Digital video input
-------------------

The DVP captures frames from a digital video sink. For a direct parallel
YUV422 source, add::

  -chardev socket,id=video,path=/tmp/d213-video.sock,server=on,wait=off
  -device digital-video-input,chardev=video,sink=/machine/soc/dvp,encoding=yuv422,width=720,height=480

The socket accepts successive frames at two bytes per pixel and no line
padding. The guest configures
the YUV422 byte order, crop, output format, frame buffer addresses and
strides. ``encoding=bt656`` takes active pixels with embedded sync codes
removed, while ``encoding=raw8`` takes one byte per pixel. The input
sends a frame when its last byte arrives. Pace frames to the guest's
capture cadence. Frames that arrive during an active capture set the
buffer-full interrupt status.

For a board configuration with a TP2825B, connect its digital output
to the DVP and target the decoder with the video input::

  -device tp2825,id=decoder,bus=i2c0,address=0x44,signal-locked=on,output=/machine/soc/dvp
  -device digital-video-input,chardev=video,sink=decoder,encoding=bt656,width=720,height=480

The I2C bus and address here are example wiring. The stock D213 machine
does not instantiate a TP2825B. The decoder provides its chip ID,
banked register access and configurable signal status. Input frames are
forwarded while the configured signal is locked. Analog decoding and
automatic standard detection are outside the model. Migration preserves
the bytes already accepted by the digital input. Configure matching
dimensions and encoding at the destination. Pause the producer and drain
the source socket before switchover, then resume at the next byte on
the destination's socket. Disconnecting a producer during normal
operation discards its unfinished frame.
The official Luban Linux DTB disables the DVP node. The QTest connects
the decoder and input stream, checks the two NV12 plane writes, verifies
line and frame interrupt delivery, and rejects an MMIO DMA target.

Luban SPI NAND root filesystem
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The board schematic identifies a Winbond W25N01GV wired to QSPI0 CS0.
The QEMU device takes a 132 MiB raw image with a 64-byte OOB area after
each 2048-byte data page. For the Luban build, initialize the medium to
``0xff`` and insert its UBI image at the ``ubiroot`` offset of 32 MiB in
the data area. That offset is the sum of preceding partition sizes in the
SDK's ``image_cfg.json``. The UBI image supplies data bytes only. This
procedure builds a root filesystem medium for direct kernel boot.

.. code-block:: sh

  python3 - "$luban/images/rootfs_page_2k_block_128k.ubi" luban-nand.raw <<'PY'
  import os
  import sys

  page = 2048
  oob = b'\xff' * 64
  block = page * 64
  erased = b'\xff' * (page + len(oob)) * 64
  start = 32 * 1024 * 1024 // block
  limit = 64 * 1024 * 1024
  with open(sys.argv[1], 'rb') as ubi, open(sys.argv[2], 'xb') as nand:
      size = os.fstat(ubi.fileno()).st_size
      if not 0 < size <= limit or size % block:
          raise SystemExit('Expected a UBI image made of 128 KiB eraseblocks')
      for index in range(1024):
          if start <= index < start + size // block:
              data = ubi.read(block)
              for offset in range(0, block, page):
                  nand.write(data[offset:offset + page] + oob)
          else:
              nand.write(erased)
  PY

Use the vendor ``u-boot.dtb``. The SDK's QSPI driver
uses dedicated DMA channels 6 and 7 for NAND page transfers and PIO for
short commands. The boot arguments add the MTD partition and start the
SDK init scripts. Use ``init=/bin/sh`` for a direct BusyBox shell.

.. code-block:: sh

  root_args='console=ttyS0,115200 earlycon mtdparts=spi0.0:64m@32m(ubiroot)'
  root_args="$root_args ubi.mtd=ubiroot root=ubi0:rootfs rootfstype=ubifs"
  ./qemu-system-riscv64 -M artinchip-d21x-d213ecv-demo -display none \
    -serial stdio -monitor none -bios "$luban/images/fw_dynamic.elf" \
    -kernel luban-d211-510.uImage -dtb "$luban/images/u-boot.dtb" \
    -drive if=none,id=nand,format=raw,file=luban-nand.raw \
    -device w25n01gv,bus=qspi0,drive=nand \
    -append "$root_args rw init=/linuxrc panic=-1"

The kernel identifies the W25N01GV and attaches the 64 MiB MTD partition
with 512 good eraseblocks. A file written and synced under BusyBox remains
readable after QEMU exits and boots again with the same image. The SDK's
``init=/linuxrc`` starts the system scripts with the original DTB. The
SDK's ``test_lvgl`` renders the 1024 by 600 instrument panel, including
the rotating gauge needle, as verified with QMP ``screendump`` and the
``artinchip_ge_finish`` trace event. Some scripts expect unmodeled devices
such as the USB device controller.
The ``artinchip_dma_task_done`` trace event confirms both receive and
transmit DMA in this boot, including the first-boot UBIFS fixup.
Add ``snapshot=on`` to the drive argument for transient writes. The SDK's
``*.img`` flashing container requires separate unpacking before individual
payloads can be placed on the medium.

For audio capture with this SDK, select a host input source with
``-audio driver=pa,in.name=SOURCE,in.voices=2,timer-period=1000`` and boot
with ``init=/bin/sh``. The ALSA devices ``hw:0,0`` and ``hw:0,1`` expose
DMIC and ADC capture respectively. The following commands were tested
with a 1 kHz tone sent to a PulseAudio monitor source on the host.

.. code-block:: sh

  arecord -D hw:0,0 -t wav -f S16_LE -c 1 -r 48000 -d 1 /tmp/dmic.wav
  arecord -D hw:0,1 -t wav -f S16_LE -c 1 -r 48000 -d 1 /tmp/adc.wav

The WAV files each contain 48000 mono samples. Both recordings recover
the input tone through the stock ALSA driver and DMA.

D213 Linux 6.18.52 with NAND
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The ``artinchip-linux`` D213 build boots its own Buildroot BusyBox from
UBIFS using the same QSPI0 PIO and NAND setup. Use the build's
``images/rootfs.ubi`` as the input to the image creation command and name
the output ``d213-nand.raw``. Filter ``images/d213ecv-demo128-nand.dtb``
with the same SoC node allowlist and QSPI edits as for Luban. Save the
result as ``d213-nand.dtb``. Copy the CPU ISA properties from QEMU's
generated DTB so Linux can enable the modeled FPU. The build's legacy
``rv64gcxthead`` property alone resulted in Linux advertising only the C
extension and leaving the FPU unavailable to userspace.

.. code-block:: sh

  d213=/home/boa/Documents/artinchip-linux/output/d213ecv-demo128-nand-linux618
  ./qemu-system-riscv64 -M artinchip-d21x-d213ecv-demo,dumpdtb=d213-qemu.dtb
  for prop in riscv,isa riscv,isa-base riscv,isa-extensions; do
    fdtput -t s d213-nand.dtb /cpus/cpu@0 "$prop" \
      $(fdtget -t s d213-qemu.dtb /cpus/cpu@0 "$prop")
  done
  gzip -dc "$d213/images/Image.gz" > d213-linux618.Image
  "$luban/host/bin/mkimage" -A riscv -O linux -T kernel -C none \
    -a 0x40000000 -e 0x40000000 -n 'D213 Linux 6.18.52' \
    -d d213-linux618.Image d213-linux618.uImage
  ./qemu-system-riscv64 -M artinchip-d21x-d213ecv-demo -display none \
    -serial stdio -monitor none -bios "$luban/images/fw_dynamic.elf" \
    -kernel d213-linux618.uImage -dtb d213-nand.dtb \
    -drive if=none,id=nand,format=raw,file=d213-nand.raw,snapshot=on \
    -device w25n01gv,bus=qspi0,drive=nand \
    -append "$root_args init=/bin/sh panic=-1"

``uname -r`` reports ``6.18.52`` at the serial shell.

For debugger access, add ``-S -gdb tcp:127.0.0.1:1234`` and connect a
RISC-V GDB using ``target remote 127.0.0.1:1234``. For QMP, add
``-qmp unix:/tmp/d213-qmp.sock,server=on,wait=off``.

I2C test devices
----------------

The four controller buses are named ``i2c0`` through ``i2c3``. For example,
append the following argument to attach a 256-byte EEPROM to the first bus.

.. code-block:: sh

  -device at24c-eeprom,bus=i2c0,address=0x50,rom-size=256

The EEPROM is an optional test peripheral. A guest driver needs the
ArtInChip I2C register layout and, with Linux, a DTB describing the attached
devices. The generated DTB currently omits the I2C nodes.

Hardware coverage
-----------------

The evidence column records the source for the address or behavior and
the software test coverage. Every row is pending physical board comparison.

.. list-table::
   :header-rows: 1
   :widths: 24 22 54

   * - Device
     - Status
     - Evidence and limits
   * - C906, hart 0
     - Implemented and Tested
     - Existing TCG C906. Bare-metal double-precision arithmetic and M-mode
       traps, RT-Thread scheduling and Linux S/U-mode boot exercised.
       C906 MAEE CSR and Sv39 layout, including strongly ordered fetch
       faults, tested. Cache timing and other vendor CSR behavior remain
       limited.
   * - BROM at ``0x0`` (64 KiB)
     - Partially Implemented
     - Direct loader and functional QSPI0 NAND loader. Verified stock
       Luban-Lite full tinySPL, FIT CRC, RT-Thread MSH and NFTL persistence.
       Verified stock Luban SPL, OpenSBI, U-Boot and Linux with UBIFS.
       Vendor ROM code, boot strapping, secure boot and DDR training
       remain unimplemented.
   * - SRAM at ``0x00100000`` (96 KiB), DDR at ``0x40000000``
     - Implemented and Tested
     - Luban-Lite D21x SoC map and D213 board configuration. Memory
       tested at the end of both ranges. DDR controller and PHY are separate.
   * - PLIC at ``0x20000000``
     - Partially Implemented
     - Luban device tree and Luban-Lite core header. SiFive-compatible
       priority, enable, threshold and claim/complete registers. M context
       first, S context second. UART, GPIO and watchdog routing tested.
       The board enables level-sensitive gateway behavior. An asserted
       source can be claimed again after completion, as exercised by
       the SDMC test.
       159 external IDs follow the Linux tree. M-mode firmware must set bit 0
       at ``0x201ffffc`` before S-mode can access the PLIC. Reset clears
       this bit. The generated device tree uses ``thead,c900-plic`` so
       OpenSBI enables delegation. Extended source registers used in SDK
       initialization remain absent.
   * - CLINT at ``0x24000000``
     - Partially Implemented
     - Vendor DT and Luban-Lite core header. Machine software interrupt
       and 4 MHz machine timer. Timer interrupt exercised by bare metal.
       Vendor supervisor compare and software interrupt registers absent.
   * - UART0–7 at ``0x18710000`` (stride ``0x1000``, IRQ 76–83)
     - Partially Implemented
     - Luban-Lite UART HAL and vendor DT. 32-bit-spaced 16550 register core,
       128-byte RX and TX FIFOs, FCR trigger levels, programmable THRE
       interrupt, HSK handshake selection and HALT control. DMA request
       ports 16 through 23 connect to UART0 through UART7 respectively.
       QTest checks both DMA directions on all eight UARTs, the RX trigger
       and receive timeout, the TX trigger, FIFO capacity, halt/resume and
       reset. The FIFO depth follows the Luban-Lite HAL. The Luban Linux
       driver advertises a 256-byte FIFO, so the depth still needs hardware
       confirmation. UART wait-cycle DMA, RXCTL, RS-485, UART CMU gating and
       precise transmission timing remain open.
   * - CMU at ``0x18020000``
     - Partially Implemented
     - ArtInChip D21x CMU register manual. GTC gate and reset and RTC bus
       gating exercised. SYSCFG uses the SDK's active-low reset bit 13,
       which the CMU register manual lists as reserved.
       GPIO and UART register bits are stored. Their clocks, reset lines
       and PLL programming remain independent of those CMU registers.
   * - GPIO at ``0x18700000`` (IRQ 68–75)
     - Partially Implemented
     - D21x GPIO register manual and Luban-Lite bank list. Pinmux,
       input, output set/clear/toggle, edge and level interrupt logic.
       Reset values and edge interrupt/W1C exercised. The board routes
       GT911 reset and interrupt through bank A. Debounce and routing
       other alternate functions remain open.
   * - GTC at ``0x19050000``
     - Partially Implemented
     - ArtInChip GTC register manual. 52-bit counter, writable while
       disabled, frequency selection, CMU gate and reset. The CLINT
       supplies its own fixed-frequency time source. Coupling GTC to
       CPU time, frequency-switch delays and debug behavior remain open.
   * - Watchdog at ``0x19000000`` (IRQ 64)
     - Partially Implemented
     - Watchdog manual and Luban-Lite HAL. Four threshold sets, service
       sequence, write protection, interrupt W1C and watchdog reset.
       Tested with virtual clock. Uses the vendor driver's 32,000 ticks/s
       convention. CMU gating and CPU debug behavior absent.
   * - SYSCFG at ``0x18000000``
     - Partially Implemented
     - D21x manual and Luban-Lite v1.0 header. Masked LDO, DDR, USB,
       SRAM clock and GMAC configuration fields with CMU clock and reset.
       USB0 resistor trim fields follow both SDK drivers and use a zero
       reset assumption pending a register capture. Vendor Linux probe
       tested. Analog effects, PSEN, and peripheral mode wiring remain open.
   * - DDR controller and PHY
     - Partially Implemented
     - APB clock gating, reset, configuration readback and the controller's
       software acknowledgement are covered by qtest. The usual boot paths
       supply ready DDR. Vendor PBP still needs ROM callbacks and training.
   * - I2C0–3 at ``0x19220000`` (stride ``0x1000``, IRQ 84–87)
     - Partially Implemented
     - D21x I2C register manual and Luban-Lite HAL. Seven-bit controller
       transfers, RX FIFO, repeated START, STOP, NACK and interrupt clearing.
       Qtest reads back an EEPROM write and checks missing-address NACK.
       Ten-bit addressing, target mode, DMA, TX FIFO timing, clock stretching
       and CMU gating remain open.
   * - RTC at ``0x19030000`` (IRQ 50)
     - Partially Implemented
     - D21x RTC manual and vendor DT. Write key, 32-bit seconds counter,
       pause and resume, one-shot alarm, IRQ masking and W1C, and backup
       retention across system reset. Qtest covers counter rollover and
       CMU bus gating while the always-on counter runs. The counter uses
       QEMU virtual time and starts at zero. Calibration and analog fields
       retain written values. The stock Luban-Lite ``test_rtc`` and
       ``date`` commands set and read the calendar. Oscillator detection,
       physical RTC_IO,
       power sequencing and persistence across QEMU exits are unavailable.
       The generated DTB describes the reset-frequency APB clock as fixed.
   * - QSPI0–3 at ``0x10400000`` (stride ``0x10000``, IRQ 44, 45, 42, 43)
     - Partially Implemented
     - D21x QSPI and CMU manuals and Luban SPI driver. Byte-mode PIO with
       FIFO backpressure, software and automatic chip select, IRQ and
       separate CMU bus and module gates. The QSPI soft reset retains
       control bits written with the self-clearing reset bit, as required
       by the Luban-Lite HAL and D213 Linux driver. Dual and quad operations
       are transferred as bytes through SSI. RX and TX DMA requests use
       FIFO watermarks. The RX request also drains remaining data after a
       burst, as required by the Luban driver with its 48-byte watermark.
       Bit mode and wire-level timing are open. The generated DTB omits QSPI.
   * - SPI NOR and NAND
     - Partially Implemented
     - W25Q64 test device via the existing SSI NOR model. The board schematic
       and Luban Winbond driver identify the W25N01GV wiring, JEDEC ID and
       page geometry. Qtest checks cache and OOB reads, protected erase,
       programming, erase, and busy status. Luban UBIFS root and persistence
       verified on a Block backend. NAND supports buffer reads and media
       bad-block markers through OOB. ECC calculation, OTP, and the full
       block protection table are open. Nonzero block-protection fields
       conservatively protect the whole device. Operation delays are fixed.
   * - ADCIM at ``0x19250000``
     - Partially Implemented
     - Semaphore, calibration control, documented reset values and CMU
       gates. Automatic calibration takes the programmed acquisition time
       at 24 MHz and samples the ideal midpoint of the 12-bit ADC range.
       Analog offset, external conversions, FIFO arbitration and the
       hardware version value remain open. The stock Luban DTB reaches past
       ADCIM probe. Qtest covers calibration, gate pause and reset.
   * - DMA at ``0x10000000``, IRQ 32
     - Partially Implemented
     - Eight channels, SRAM and DDR copies with linear or fixed RAM addresses
       in memory-to-memory mode, repeating 32-bit RAM fill, linked
       descriptors, residue, pause, completion and address-error IRQs, and
       CMU gating and reset.
       QSPI0 through QSPI3 connect to request ports 10, 11, 8 and 9.
       PSADC, codec and all eight UARTs also connect to their SDK request ports.
       Qtest verifies memory copies, a fill with a partial final word,
       pause/resume, chain and half-completion, IRQ W1C,
       rejection of MMIO on memory ports, and a NOR program/read round trip
       through QSPI FIFO DMA, including byte-wide FIFO reads to a
       word-configured memory endpoint. Luban boots from a NAND UBIFS
       root over QSPI0 using DMA. Other request ports, exact burst timing and wait cycles
       remain open.
   * - SID at ``0x19010000``
     - Partially Implemented
     - Read-only virtual fuses through the shadow window and direct read
       command, with bus and module gates. The board sets the DDR3 128 MiB
       feature field using the encoding in Luban-Lite ``ram_param.c``.
       Fuse offsets are relative to the shadow window at ``0x19010200``.
       The four little-endian words of the D213 CHIPID at offsets
       ``0x10``, ``0x14``, ``0x18`` and ``0x1c`` can be supplied with
       ``-global artinchip-sid.chipid-word0=VALUE``, ``chipid-word1``,
       ``mark-word`` and ``cp-word`` respectively. The CP revision uses
       bits 25:20 of the last word. The controller register at
       ``0x1901001c`` is distinct and has no inferred package value.
       The board fixes bits 23:20 of ``feature-word`` at offset ``0x24``.
       Synthetic temperature trim occupies bits 19:16 of that word.
       The boot and security configuration words at ``0x30`` and ``0x38``
       default to zero and can be set for register diagnostics with
       ``-global artinchip-sid.boot-config-word=VALUE`` and
       ``-global artinchip-sid.security-word=VALUE``. ROM boot selection
       and SPI encryption are independent of these diagnostic settings.
       Programming, factory IDs, security authentication and physical read
       timing remain open. The Luban
       Linux SID probe and the Luban-Lite DDR information read run on QEMU.
   * - CAN
     - Partially implemented
     - CAN0 and CAN1 are mapped at ``0x19230000`` and ``0x19231000``
       with PLIC sources 88 and 89. The model supports classical CAN
       frames, acceptance filters, self-reception, receive FIFO overrun,
       and W1C interrupt status. Link the controllers to QEMU CAN buses
       with ``-object can-bus,id=can0 -M artinchip-d21x-d213ecv-demo,canbus0=can0``.
       QTest exercises traffic between both controllers, IRQ delivery,
       missing acknowledgment, clock gating, and reset. ``canstat`` finds
       both controllers in stock Luban-Lite. Guest CAN traffic and SocketCAN
       integration await testing. Transmission
       performs one functional attempt. Arbitration, automatic retries,
       bus-off recovery, and real-board timing remain open.
   * - SD/MMC
     - Partially implemented
     - SDMC0 through SDMC2 are mapped at ``0x10440000``, ``0x10450000``
       and ``0x10460000`` with PLIC sources 46 through 48 and separate
       CMU clocks and resets. QTest verifies card enumeration, PIO writes,
       chained DMA reads, persisted block data, descriptor ownership,
       interrupt delivery, reset and command timeout without a card.
       Controller soft reset preserves configuration registers, including
       the interrupt mask and card clock. The host information register
       advertises the modeled 32-bit FIFO accesses. The stock Luban Linux
       driver enumerates a card on SDMC1, mounts FAT and reads and writes files.
       DMA runs synchronously on command issue. Clock tuning, transfer
       timing and resuming DMA after a descriptor error remain open. The
       stock Luban-Lite image mounts and reads FAT on SDMC1 after NAND boot.
   * - Ethernet
     - Partially implemented
     - The GMAC instances are mapped at ``0x10280000`` and ``0x10290000``
       with PLIC sources 39 and 40. The D213 board connects its RTL8201F
       RMII PHY to GMAC0. Clause 22 MDIO implements the basic link and
       negotiation registers. DMA channel 0 supports descriptor rings
       and chains, scatter TX, one-descriptor RX, interrupt status and
       checksum insertion for supported IP packets. QTest covers PHY
       identification and reset, clock gating, Ethernet frame transfer
       over a socket, descriptor ownership, IRQ clearing and DMA errors.
       The stock Luban 5.10 driver exchanges traffic with the stock DTB.
       PHY vendor pages, GPIO PHY reset, PTP, the
       second DMA channel, split RX across descriptors, additional MAC
       address filters, loopback, and precise clock and PHY timing remain
       open. GMAC1 has no connected PHY.
   * - Crypto Engine
     - Partially implemented
     - CE v1.0 at ``0x10020000`` uses PLIC source 33 and the CE CMU
       clock and reset. The model executes bounded RAM DMA descriptor
       chains for AES ECB and CBC with software-supplied keys. Builds
       with GMP also support 512-, 1024- and 2048-bit RSA modular
       exponentiation. QTest verifies AES known-answer vectors, RSA or
       its unsupported-algorithm status, W1C, IRQ, DMA errors, gating
       and reset. The stock Luban Linux driver completes RSA while
       loading its regulatory certificate. Digest algorithms, hardware
       keys, secure SRAM and eFuse access remain open. The register
       reference is the `D21x CE register guide
       <https://aicdoc.artinchip.com/topics/ic/ce/ce-register-d21x.html>`__.
   * - GPAI
     - Partially implemented
     - GPAI v1.0 at ``0x19251000`` shares the ArtInChip eight-channel model,
       with PLIC source 92 and CMU register ``0x9a4``. QTest verifies a
       channel 7 conversion and FIFO sample, completion interrupt and
       acknowledgement, clock gating and reset. The CMU currently supplies a
       fixed 24 MHz proxy for APB1. The stock Demo128 device tree disables GPAI.
       Enabling GPAI and channel 7 in a diagnostic copy of the DTB lets the
       unchanged Luban Linux driver report ``2098`` and ``1385`` through
       ``in_voltage7_raw`` for injected codes 2048 and 1335. The additional
       50 comes from the SDK's ADCIM calibration offset.
   * - Power System ADC
     - Partially implemented
     - PSADC v1.0 at ``0x18210000`` uses PLIC source 28, DMA ports 4 and
       5, and CMU register ``0x818``. Both queues support software-triggered
       sequences, channel tags, completion and FIFO interrupts, threshold
       DMA requests, and FIFO error status. Combined mode joins the two
       node tables and uses FIFO1. A clock gate pauses conversion and
       restarting the clock restarts the current sample. Concurrent
       triggers are ignored while a queue is active. The input is a fixed
       12-bit code, selectable with
       ``-global artinchip-psadc-v10.sample-code=0x5a5`` (default ``0x800``).
       QTest checks sample order, IRQ, W1C, overflow, underflow, both DMA
       requests, clock gating and reset. Same-build migration preserved
       queued data and resumed a conversion in progress. The stock
       Luban Linux image leaves its PSADC driver disabled. With the
       unmodified vendor driver built separately as a module against the
       same kernel configuration and ``Module.symvers``, that image read
       ``1445`` twice from ``in_voltage6_raw`` with input code ``0x5a5``.
       The CVRA and CVRB signals from PWMCS trigger Q1 and Q2 respectively.
       QTest follows a CVRB-triggered Q2 sample through FIFO DMA into DDR,
       checking the channel tag, DMA residue and PLIC completion.
       Analog input, automatic calibration, external pin triggering, and
       HCL remain open. See the `D21x PSADC register guide
       <https://aicdoc.artinchip.com/topics/ic/psadc/psadc-register-d21x.html>`__.
   * - PWMCS ePWM
     - Partially implemented
     - Six v1.0 channels use the register windows at ``0x18200000`` and
       ``0x1820f000``. QTest covers up, down, and up/down waveforms,
       compare events, PLL_INT1 division, independent APB and module
       gates, and CMU reset. CVRA and CVRB support zero, period, and
       direction-specific compare sources with independent prescalers
       and event flags. QTest verifies the
       resulting ADC samples in both queues and their PLIC interrupt.
       The same counter events drive independently prescaled ePWM
       interrupts on PLIC source 25. QTest covers compare A and B,
       the shared level interrupt, per-channel flag clearing, and reset.
       Software-forced synchronization loads the v1.0 phase register
       and selects the post-sync direction in up/down mode. QTest checks
       the resulting output edges and phase register migration.
       Six pinmuxed fault inputs can override A/B output levels and
       assert PLIC source 24. Two QEP channels at ``0x18202000`` use
       PLIC source 27. Ordinary PWM at ``0x19240000`` uses PLIC source
       90 and has a separate CMU gate and reset. Ordinary PWM pad
       mux assignments and external EPWM sync remain open. See the
       `D21x ePWM register guide
       <https://aicdoc.artinchip.com/topics/ic/pwmcs/d21x/pwmcs-epwm-register-d21x.html>`__.
   * - PWMCS CAP
     - Partially implemented
     - Three v1.0 capture channels at ``0x18201000`` use the PWMCS bus
       and module clocks, global clock bits 16–18 and PLIC source 26.
       The model routes muxed PD and PE pads and internal ePWM signals.
       QTest verifies PD14 and internal ePWM timestamps, interrupt
       acknowledgment, module clock gating, CMU reset and migration
       with capture in progress. Capture PWM output, the
       remaining interrupt sources and stock SDK capture remain open.
   * - Temperature sensor controller
     - Partially implemented
     - TSEN v1.0 at ``0x19253000`` routes channel interrupts to PLIC
       source 94. Both channels support timed single and periodic
       sampling with nominal fixed ADC values, overrun flags and W1C.
       QTest covers conversion, IRQ, clock gating and CMU reset.
       Conversion timing uses a fixed 24 MHz clock and restarts after
       gating. Alarm thresholds, analog calibration and real-board
       reset values remain unverified.
   * - Warm reset information
     - Partially implemented
     - WRI v1.0 at ``0x1900f000`` records initial power-on and watchdog
       reset flags. QTest verifies W1C and preservation of the watchdog
       flag across system reset. The stock firmware reports Power-On.
   * - Display Engine, LVDS and parallel RGB
     - Partially implemented
     - DE at ``0x18a00000`` generates VBlank on PLIC source 59 and
       composites packed RGB UI rectangles over the video layer. RGB
       formats include the SDK's 16-bit 1555, 5551, 565 and 4444 layouts.
       The video layer also accepts YUV420P, NV12/NV21, YUV422P, NV16/NV61,
       YUYV/YVYU/UYVY/VYUY, YUV444P and YUV400 with programmable color
       conversion and nearest-neighbor sampling using the scaler phases
       and ratios. QTest checks RGB565, ARGB4444 pixel alpha, planar and
       packed YUV pixels through QMP, framebuffer latching, LVDS enable,
       VBlank and underflow. The UYVY case samples luma and chroma from
       different rows and checks rejection of a short packed stride.
       LVDS link control is functional. The parallel RGB controller at
       ``0x18800000`` provides the enable and format registers; its video
       output is ORed with LVDS to drive DE output-enable. RGB timing
       generation, PHY timing,
       polyphase filtering, additional video formats, writeback and
       real-board comparison remain open.
   * - Audio codec
     - Partially implemented
     - Codec v1.0 at ``0x18610000`` provides PCM playback, digital and
       analog capture paths, FIFOs and DMA requests. The stock RT-Thread
       image completes codec initialization and plays packed stereo PCM
       via 32-bit DMA writes. QTest checks register reset, FIFO flush,
       mono and stereo WAV samples, and 16-bit capture DMA from both DMIC
       and ADC using the silent backend. The board uses QEMU's default
       audio backend. Select it with
       ``-audio driver=none`` for headless runs. A build with PulseAudio
       support can select a capture source with
       ``-audio driver=pa,in.name=SOURCE,timer-period=1000``.
       A host-generated 1 kHz tone fed through a PulseAudio monitor
       yielded 2048 signed 16-bit DMA samples on each capture path in
       direct register tests. These tests covered the host backend,
       codec FIFO and guest RAM, and used a synthetic source. The stock
       Luban Linux image records the tone from both paths with ALSA. The
       stock Luban-Lite Demo128 image plays a 48 kHz stereo WAV from SD.
       The recorded 576000 PCM bytes matched its input. RT-Thread
       recording, gain, mixing, filters, fade and analog signal behavior
       remain unverified.
   * - Graphics Engine
     - Partially implemented
     - GE at ``0x18b00000`` supports solid and linear gradient fills, packed
       RGB blits, flips, right-angle rotation, nearest-neighbor scaling and
       RGB blending with a separate background surface. QTest verifies
       both directions of 16-bit format conversion for the 1555, 5551 and
       4444 layouts, including red/blue swaps and alpha placement. Blend
       factors use register-selected pixel, global or combined alpha. The model
       supports opaque blend output and source premultiplication. RGB
       color keying selects the background when a source pixel matches
       the programmed 24-bit RGB value. QTest covers keying by itself
       and with alpha blending on the pixels that do not match. Other tests
       check output pixels, row padding, PLIC source 60, clock gating,
       and rejection of invalid DMA targets. Gradients use the programmed
       signed 9.16 ARGB steps in either direction. Fractional truncation
       and saturation are exercised in QTest and await hardware comparison.
       The scaler uses the programmed Q16 phases and ratios for packed
       RGB and luma in channel 0 and for chroma in channel 1. Both
       channel banks use the output size before right-angle rotation,
       as programmed by Luban-Lite's ``ge_config_scaler()``. Sampling
       uses nearest neighbor. QTest checks independent NV12 component
       coordinates, edge clamping, rotation, padded strides and
       rejection of inconsistent dimensions before output writes.
       The hardware's polyphase coefficients remain open. Source blits
       convert YUV420P, NV12/NV21, YUV422P, NV16/NV61, packed YUYV/YVYU/
       UYVY/VYUY, YUV400 and YUV444P using the source CSC registers.
       QTest checks all four packed byte orders and invalid chroma
       addresses for NV12. Command mode reads register groups
       from a guest RAM ring of up to 64 KiB, including groups split at
       the ring boundary. QTest checks multiple fills in one batch, the
       final completion IRQ and rejection of truncated or invalid groups.
       A same-build migration resumed a batch between its two fills.
       Rotation1 implements fixed-point rotation around independently
       programmed source and destination centers, using nearest-neighbor
       sampling for packed RGB. Pixels outside the rotated source retain
       their destination values. QTest checks the signed sine value and
       preserved surrounding pixels. The stock Luban Linux LVGL demo
       exercises this in normal mode. Real-board sampling precision,
       Linux command queue integration, YUV color keying and YUV output
       remain open. The model uses ordered dithering for packed 16-bit
       RGB output. QTest checks RGB565 quantization. The hardware's dither
       algorithm and guest scratch-buffer traffic remain unverified.
       See the `D21x GE functional description
       <https://aicdoc.artinchip.com/topics/ic/ge/ge-function-d21x.html>`__.
   * - GT911 touchscreen
     - Partially implemented
     - The Demo128 configuration connects slave address ``0x5d`` on I2C3,
       reset at PA.8 and interrupt at PA.9. The model exposes product ID,
       configuration and one contact from QEMU absolute pointer events.
       The board defaults to falling-edge reports as expected by the
       vendor Linux DTB. A valid guest configuration can change the mode.
       QTest checks repeated-start byte reads, press and release reports,
       GPIO interrupt delivery and reset. The stock Luban Linux driver
       delivers QMP-injected press coordinates and release through evdev.
       Stock Luban-Lite responds to a click on the LVGL home screen by
       opening the instrument panel. Multitouch, alternate address
       selection, low-power commands and migration with a pending report
       remain open.
   * - Video Engine
     - Partially implemented
     - VE v1.0 at ``0x18c00000`` executes single-buffer PNG and raw
       DEFLATE jobs using zlib, with bounded guest DMA and interrupt 61.
       QTest verifies decoded bytes and PNG pixels, row padding, output
       overflow and interrupt clear. The guest supplies DEFLATE data
       and PNG metadata through the native registers. When libjpeg is
       available at build time, baseline JPEG decoding reconstructs the
       header from the guest's table RAM and writes planar or semiplanar
       samples. QTest checks decoded pixels, stride, DMA errors and IRQs.
       Builds without libjpeg return a JPEG error interrupt. The stock
       MPP startup animation and LVGL screen exercise JPEG and PNG
       decoding. JPEG supports independent power-of-two downscaling on
       each axis using an average of the decoded plane samples. QTest
       covers asymmetric scaling, a padded input MCU grid and untouched
       output padding. The SDK's ``pic_test`` verifies symmetric scaling
       with semiplanar output. JPEG also supports right-angle rotation
       and mirroring. The model positions active pixels within the
       padded output surface according to the transform. QTest checks
       the rotated pixel order and padding. The SDK picture test renders
       all three angles and both mirror directions with NV12 output.
       The scaler's exact hardware filter and rounding have yet to be
       measured. Baseline JPEG encoding consumes the programmed reciprocal
       quantization and Huffman tables, then appends the scan and EOI to
       the guest's header. QTest verifies grayscale output, an undersized
       output buffer, write pointer updates and IRQ acknowledgement. The
       unmodified SDK encoder was exercised with planar YUV420. The model
       also accepts NV12, planar YUV422 and planar YUV444 inputs, which
       await guest integration tests. Encoding currently uses the aligned
       width in the size register and a single contiguous stream window.
       Multipart input, progressive JPEG and register-driven
       cropping remain open.

       The Luban-Lite H.264 HAL submits a slice data bit offset after
       parsing the slice header. In a physical memory capture of the
       first ``player_demo -i /sdcard/cartoon.mp4`` submission, all 2361
       bytes matched the MP4 sample. The packet held a length-prefixed
       SEI and IDR NAL and retained the slice header. The demo's SPS and
       PPS were in the MP4 ``avcC`` box and absent from the submitted
       packet. The HAL writes selected parameter-set fields to MMIO
       and programs reference lists and picture slots separately.
       With libavcodec enabled, VE reconstructs a standalone IDR picture
       from the programmed intra slice and preserves entropy data and
       byte alignment. It supports a progressive 8-bit 4:2:0 frame with
       one complete slice, including input that wraps once in the DMA ring.
       The model reconstructs
       4 by 4 and 8 by 8 scaling lists from the programmed tables.
       CAVLC and CABAC are supported. The model writes planar YUV420,
       NV12 or NV21 into the selected picture slot. QTest uses a
       non-byte-aligned I_PCM slice to check NV21 samples, untouched
       stride padding, a wrapped DMA read, rejection of input larger than
       the ring, the completed macroblock count,
       interrupt delivery, W1C and reset. A CAVLC or CABAC P slice can
       use up to 16 list 0 entries, with a 24 MiB limit on unique reference
       samples per job. The emulator reads the guest surfaces and losslessly
       seeds the host decoder with CAVLC I_PCM pictures before submitting
       the P slice. List modifications preserve the picture identity of
       repeated entries while allowing separate prediction weights. For
       CABAC it emits
       a separate PPS and uses the programmed context initialization ID.
       This keeps reference storage in guest RAM and requires no
       persistent host codec state. Explicit P prediction weights come
       from the luma and chroma denominators and indexed weight table.
       QTest checks P slices in both entropy modes, including independent
       luma and chroma offsets on NV21 output. It also exercises selection
       and weighting of a second list entry, including a repeated picture.

       On an unchanged Demo128 build, the first intra frame decoded by
       ``player_demo -i /sdcard/cartoon.mp4`` matched all 870912 NV12
       bytes of the uncropped 1008 by 576 host decode. The stock player
       also decoded a generated single-slice 176 by 144 CABAC clip.
       Its intra frame and P frames 1, 15 and 31 (zero-based) matched
       the host decode byte for byte. CAVLC P frames 1, 4 and 50 of
       ``cartoon.mp4`` also matched the host decode. The stock player
       reached end of stream on that 504-frame clip and on a generated
       32-frame explicitly weighted CABAC clip with no VE job failures.
       The final frame of each clip matched the host decode byte for byte.
       The same held for two generated 32-frame CABAC clips with non-flat
       scaling lists, including an asymmetric custom intra luma list.
       Two generated 176 by 144 clips using distinct and repeated P
       references each completed 32 jobs in the stock player. Their final
       CAVLC and CABAC frames each matched all 38016 host-decoded NV12 bytes.
       This verifies functional playback, not real-time performance.
       The ``artinchip_ve_avc_finish`` trace event reports each job's
       macroblock count (zero on error) and output picture slot.
       B slices, multi-slice jobs and interlace are unsupported.
       They report the AVC error status instead
       of returning a successful frame. With the stock player, an
       H.264 test clip with two slices per intra picture hit the payload
       rejection path on its first job. A separate single-slice B-frame
       clip decoded two reference pictures before hitting the unsupported
       slice error. The guest reported ``AVC_ERROR`` in both cases.
       In a standalone libavcodec 61.19.101 test, feeding the two slices
       in one packet produced an error-free frame. Feeding them separately
       with ``AV_CODEC_FLAG2_CHUNKS`` deferred output until the second
       slice. All 38016 output bytes matched, but the decoder still
       signaled a concealment error. The backend must reconcile decoded
       pixels and hardware slice-level completion before enabling this
       path.
       Builds without libavcodec report the same error status for all AVC
       jobs.
   * - USB host
     - Partially implemented
     - Both ports provide an EHCI controller and an OHCI companion at
       ``0x10210000`` and ``0x10220000``, with PLIC sources 35 through 38.
       QTest verifies controller layout, clocks, resets and PHY register
       readback. Stock Luban-Lite initializes both controller types and
       enumerates an EHCI mass-storage device as ``/dev/sda`` in CherryUSB.
       The Demo128 ELF has the weak ``usbh_msc_run`` callback and does
       not create a corresponding RT-Thread block device for mounting.
       For example, to check high-speed enumeration,
       attach with ``-drive if=none,id=usb,format=raw,file=usb.raw`` and
       ``-device usb-storage,bus=usb-bus.0,port=1,drive=usb``. Stock Luban
       Linux mounts a USB1 FAT disk, reads a host-created file and persists
       a guest-created file through EHCI bulk transfers. The host clock
       gates register visibility. Internal controller timing while gated,
       electrical PHY behavior and OHCI in-flight state migration remain
       open.
   * - USB device controller
     - Partially implemented
     - The controller at ``0x10200000`` uses PLIC source 34 and the
       ``0x41c`` CMU register. EP0 control, bulk endpoints, interrupt IN,
       buffer DMA, PIO FIFOs and USB0 role routing are implemented.
   * - DVP and TP2825B
     - Partially implemented
     - The DVP at ``0x18830000`` uses PLIC source 57 and the ``0x890``
       CMU register. It writes cropped raw, NV16 or NV12 frames with
       programmed strides. Buffer registers latch at the frame boundary.
       The line IRQ is a functional notification before frame completion.
       Input pin timing and interlaced field handling need further
       hardware comparison.
   * - I2S
     - Experimental
     - I2S0 and I2S1 at ``0x18600000`` and ``0x18601000`` use PLIC sources
       52 and 53, DMA request ports 12 and 13, and PLL_FRA1 module clocks.
       Master-clocked stereo linear PCM internal loopback supports the
       default channel order, TX and RX FIFOs, threshold DMA requests,
       interrupts, clock gates and reset. QTest transfers signed 16-bit and
       32-bit samples through both DMA directions. With DOUT enabled,
       stereo playback drains the TX FIFO at the programmed frame rate
       without looping data into RX or producing host audio. Slave
       clocking, multi-channel TDM and companded formats remain open. The
       stock Demo128 device tree leaves both I2S controllers disabled.

The CMU, SYSCFG, GPIO, GTC, watchdog, RTC, ADCIM and I2C each define VMState.
DE, LVDS, GE, VE and the codec define VMState for register state and any
pending job or buffered samples. GE queue migration was exercised with
qtest. A same-build TCG migration
preserved RAM, GPIO output, CMU configuration and
the running GTC and watchdog counts. A same-build RTC migration preserved the bus gate,
counter, backup data and armed alarm, which fired after resume. In-flight
I2C migration needs separate testing. A same-build TCG migration with
W25N01GV selected resumed a partly transmitted READ ID command and returned
the expected ID. The NAND VMState covers chip state and the page cache.
Media resides in the Block backend and requires corresponding storage on
the destination.
Same-build qtest migration preserved an ADCIM calibration paused by its
module clock gate. It completed after the clock was re-enabled.
In a same-build QSPI DMA migration, the source clock gate paused a read
with 64 bytes left. The destination restored the pending FIFO data and
finished the transfer after enabling the DMA clock.
In a same-build UART7 migration, the source halted transmission with three
bytes in the TX FIFO and one byte left in the DMA descriptor. The
destination released HALT and received all four bytes in loopback order.
Device-model reuse on other ArtInChip SoCs requires checking the IP revision,
offsets, reset values and interrupt routing. The board's memory and boot
configuration live separately from SoC MMIO wiring and device models.

Register references
-------------------

* Luban-Lite ``bsp/artinchip/sys/d21x/include/aic_soc.h`` and
  ``core_rv64.h`` describe the SoC address and CLINT/PLIC layout.
* The Luban Linux SDK ``target/d211/common/d211.dtsi`` gives the vendor
  Linux view of the devices and IRQs.
* The D213ECV-DEMO-V4-0 schematic and the Luban 5.10
  ``drivers/net/ethernet/artinchip/aicmac_*`` driver files describe the
  RMII wiring, MDIO fields, DMA descriptors and interrupt handling.
* ArtInChip D21x register descriptions for
  `ADCIM <https://aicdoc.artinchip.com/topics/ic/adcim/adcim-register-d21x.html>`__,
  `CMU <https://aicdoc.artinchip.com/topics/ic/cmu/cmu-register-v1-d21x.html>`__,
  `DMA <https://aicdoc.artinchip.com/topics/ic/dma/dma-register-1.2-d21x.html>`__,
  `GPIO <https://aicdoc.artinchip.com/topics/ic/gpio/gpio-register-d21x.html>`__,
  `GTC <https://aicdoc.artinchip.com/topics/ic/gtc/gtc-register-d21x.html>`__,
  `watchdog <https://aicdoc.artinchip.com/topics/ic/watchdog/watchdog-register-d21x.html>`__,
  `I2C <https://aicdoc.artinchip.com/topics/ic/i2c/i2c-register-d21x.html>`__,
  `I2S <https://aicdoc.artinchip.com/topics/ic/i2s/i2s-register-d21x.html>`__,
  `UART <https://aicdoc.artinchip.com/topics/ic/uart/uart-register-d21x.html>`__,
  `USB device <https://aicdoc.artinchip.com/topics/ic/usb-device/usbdev-register-d21x.html>`__,
  `SYSCFG <https://aicdoc.artinchip.com/topics/ic/syscfg/syscfg-register-d21x.html>`__
  and `RTC <https://aicdoc.artinchip.com/topics/ic/rtc/rtc-register-d21x.html>`__
  provide register reset values and field semantics.
* The `openC906 RTL <https://github.com/T-head-Semi/openc906>`__ modules
  ``aq_cp0_ext_csr``, ``aq_mmu_ptw`` and ``aq_mmu_utlb`` describe MAEE
  reset and write behavior, the PTE physical address width and the
  strongly ordered instruction access check.

Code provenance
---------------

The D21x implementation in this fork contains AI-generated experimental
code. QEMU's code provenance policy in ``docs/devel/code-provenance.rst``
excludes contributions that
include or derive from AI-generated output. Any future upstream effort
requires independently authored changes that comply with that policy.
