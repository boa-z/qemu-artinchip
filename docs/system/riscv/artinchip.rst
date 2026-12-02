ArtInChip platform maintenance
==============================

The ArtInChip machines in this fork share device models across four SoC
families. The board chapters describe their SDK configurations, boot media,
and tested peripheral paths. See :doc:`artinchip-coverage` for the inventory.

Family and board names
----------------------

Use the SoC family in source and Kconfig names. Under ``hw/riscv/``, put
the CPU, address map, interrupt wiring, and integrated peripherals in
``artinchip_<family>.c``. Put the machine registrations, RAM configuration,
flash and other board devices, and boot options in
``artinchip_<family>_boards.c``. Put the SoC state and public declarations
under ``include/hw/riscv/``.

.. list-table:: Platform files by SoC family
   :header-rows: 1

   * - Family and target
     - SoC source
     - Board source
     - Kconfig
   * - D12P (RV32)
     - ``artinchip_d12p.c``
     - ``artinchip_d12p_boards.c``
     - ``ARTINCHIP_D12P``
   * - D13x (RV32)
     - ``artinchip_d13x.c``
     - ``artinchip_d13x_boards.c``
     - ``ARTINCHIP_D13X``
   * - D21x (RV64)
     - ``artinchip_d21x.c``
     - ``artinchip_d21x_boards.c``
     - ``ARTINCHIP_D21X``
   * - D33x (RV64)
     - ``artinchip_d33x.c``
     - ``artinchip_d33x_boards.c``
     - ``ARTINCHIP_D33X``

Use ``artinchip-<family>-<board>`` for machine names. Include the medium
when it identifies a distinct board configuration. Use the board identity
from the hardware documentation and SDK configuration. The D13x NOR SDK
configuration uses D133CBV-QFN88-V1-0 with an RTL8201F PHY. The D33x
Demo132 model has its own 128 MiB RAM and board configuration, while the
D33x Demo model supports the distinct NAND, NOR and eMMC SDK configurations.

.. list-table:: Machine names for existing commands
   :header-rows: 1
   :widths: 44 56

   * - Previous ``-M`` value
     - Current ``-M`` value
   * - ``artinchip-d126-demo124-nor``
     - ``artinchip-d12p-d126-demo124-nor``
   * - ``artinchip-demo88-nand``
     - ``artinchip-d13x-demo88-nand``
   * - ``artinchip-d133cbv-nor``
     - ``artinchip-d13x-d133cbv-nor``
   * - ``artinchip-d213-evb``
     - ``artinchip-d21x-d213ecv-demo``
   * - ``artinchip-d33x-demo132-nand``
     - ``artinchip-d33x-demo132-nand``
   * - ``artinchip-d33x-demo``
     - ``artinchip-d33x-demo``

Use the current values in scripts and launch configurations. The four
replaced names are removed from the machine registry. The machine options,
device types, bus names, instance paths, RAM IDs, and VMState names used by
the boards retain their existing spellings, including historical names in
RAM IDs. The machine QOM types follow the new names. The abstract D13x
machine parent is now ``artinchip-d13x-board-machine``. Cross-revision
migration of a renamed machine and loading its old saved VM state are
unverified. The I2S migration QTest covers migration between processes
running the current build.

Boot ROM and SDK assets
-----------------------

From the QEMU source root, run ``make -C roms/artinchip BUILD_DIR=/absolute/path``
to build the profiles below. The Makefile produces an ELF and a raw binary
for each profile. Set ``CROSS_COMPILE`` to select a GCC and objcopy prefix
with support for the RV32 ILP32 and RV64 LP64 ABIs. The default is
``riscv64-unknown-elf-``. Pass the raw binary to ``-bios`` where the board
chapter calls for a replacement ROM.

.. list-table:: Boot ROM profiles
   :header-rows: 1

   * - Target binary
     - Medium and boot path
   * - ``artinchip-d12p-nor-rom.bin``
     - QSPI NOR, PBP2 and SDK SPL
   * - ``artinchip-d13x-nand-rom.bin``
     - QSPI NAND, AICP table and SDK SPL, with optional vendor PBP
   * - ``artinchip-d13x-nor-rom.bin``
     - QSPI NOR, SDK SPL, with optional vendor PBP
   * - ``artinchip-d33x-nand-rom.bin``
     - QSPI NAND, PBP2 and SDK SPL for Demo132 or Demo
   * - ``artinchip-d33x-nor-rom.bin``
     - QSPI NOR, PBP2 and SDK SPL for Demo
   * - ``artinchip-d33x-mmc-rom.bin``
     - SDMC0 eMMC, PBP2 and SDK SPL for Demo

The two packaged D13x binaries in ``pc-bios/`` supply the default ROMs
for ``boot-nand=on`` and ``boot-nor=on``. On D21x, ``boot-nand=on`` uses
the host-side model in ``hw/riscv/artinchip_d21x_boot.c``. Its normal path
supplies ready DDR and loads the SDK SPL. Its vendor PBP diagnostic and
the remaining ROM and PHY requirements are documented in :doc:`artinchip-d21x`.

Use ``scripts/artinchip-d13x-nand.py`` and ``scripts/artinchip-d33x-nand.py``
to prepare the corresponding NAND fixtures. The D13x wrapper still invokes
``tools/artinchip-demo88-image.py`` in the external PBP ROM project. The
``QEMU_TEST_*`` asset variable names and the SDK board, firmware and image
names retain their existing spellings. See the board chapters for their
expected byte layout and geometry.

Device models and validation
----------------------------

Place peripherals by subsystem under ``hw/``. Reuse the existing model
when the register interface matches and express the SoC's instance count,
addresses, IRQs and clock wiring in the SoC file. For example, the shared
ArtInChip capture model supplies eCAP and CAP variants. Select distinct
models where the register or DMA protocol differs, as with D12P's CAN FD
controller and D33x's Bosch M_CAN. Keep PHY choice, panel wiring, and boot
media in the board file.

Keep reusable CPU and QEMU fixes on ``feat/qemu-common`` above ``master``.
Rebase ``feat/artinchip`` onto that branch for SoCs, boards, ROMs, and board
tests. Use an independent target such as RISC-V ``virt`` for CPU probes or
x86 ``q35`` for the shared EHCI and PPM tests. Use board QTests for bus and
device wiring and functional tests with SDK images for reset-to-firmware
and guest-visible behavior. Keep downstream AI-assisted changes on this
fork. See ``UPSTREAM.md`` for the branch workflow and provenance inventory.

December 2026 regression results
--------------------------------

The test builds used upstream ``3c061218fcf3`` as the branch baseline.
Both RISC-V system targets built successfully. ``-machine help`` listed
the six ArtInChip machines above, and all four replaced names returned
``unsupported machine type``. The board suites passed with the SDK fixtures
described in the individual board chapters.

.. list-table:: Board test results
   :header-rows: 1

   * - Family
     - Board QTest cases
     - Functional cases and exercised boot paths
   * - D12P
     - 35
     - 3, stock NOR, SD card and invalid boot resources
   * - D13x
     - 47
     - 16, stock NAND and NOR with PBP, plus synthetic boot and CLIC tests
   * - D21x
     - 71
     - 9, stock Linux and RT-Thread NAND, legacy PBP entry and direct boot
   * - D33x
     - 78
     - 19, Demo132 and Demo NAND, Demo NOR and Falcon NOR, eMMC,
       synthetic boot and mixed-width hart tests

The full ``qtest-riscv32`` and ``qtest-riscv64`` suites yielded 42 passing
test programs and two CD-ROM programs with no applicable cases. RV32 and
RV64 OpenSBI tests passed eight cases and skipped two machines absent from
the build. The C9xx and C907FD functional suites passed 27 and one cases,
respectively. On x86_64, the EHCI and VGA suites passed six and seven cases.
Reverting each associated fix in a temporary build caused its new
regression case to fail.

All six ROM profiles rebuilt to byte-identical binaries against the old
sources with the same compiler and profile options. The two packaged D13x
ROMs kept their original contents. The renamed NAND import commands each
produced a 138,412,032-byte backend from the SDK container. The Sphinx
documentation build passed with warnings treated as errors.

Use the Meson ``qtest-riscv32`` and ``qtest-riscv64`` suites for the device
checks. Run the ``func-riscv32-artinchip_*`` and ``func-riscv64-artinchip_*``
tests with the ``QEMU_TEST_*`` variables from the board chapters. D12P's SD
test requires ``mformat`` and ``mcopy``. D33x fixture tests require the SDK
images, SPL and ARTVG module for their respective cases. The full D33x
functional suite needed about nine minutes in this run. Allow enough time
when running under load, for example with Meson ``--timeout-multiplier 3``.

For hardware that still needs validation, see the limitations in the
board chapters and the :doc:`artinchip-coverage` matrix. The D21x legacy
PBP entry test does not exercise successful vendor DDR training. D33x
external DDR boot tests cover the SDK's 128 MiB and 256 MiB configurations.
