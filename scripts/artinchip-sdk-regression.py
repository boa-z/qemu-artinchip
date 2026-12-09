#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

"""Run the downstream ArtInChip cold-boot release tests with pinned assets."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys


PROFILES = {
    'd12p': ('riscv32', 'ArtInChipD126', {
        'D126_NOR': ('vendor_nor_reset',),
    }),
    'd12x': ('riscv32', 'ArtInChipDemo68', {
        'D12X_NOR': ('sdk_original_pbp', 'sdk_nor_backup_pbp', 'sdk_corrupt_pbp'),
    }),
    'd13x': ('riscv32', 'ArtInChipD13x', {
        'D133CBV_NOR': ('vendor_nor_pbp_reset',),
        'D133CBV_NAND': ('vendor_nand_pbp_reset',),
    }),
    'd21x': ('riscv64', 'ArtInChipD213StockNAND', {
        'D213_LINUX_NAND': ('stock_linux_nand', 'guest_rom_linux_shell'),
        'D213_RTTHREAD_NAND': ('stock_rtthread_nand', 'guest_rom_rtthread_shell'),
    }),
    'd33x': ('riscv64', 'ArtInChipD33x', {
        'D33X_NAND': ('vendor_nand_demo132_training_replay',),
        'D33X_DEMO_NAND': ('vendor_demo_nand',),
        'D33X_DEMO_NOR': ('vendor_demo_nor',),
        'D33X_DEMO_FALCON_NOR': ('vendor_demo_falcon_nor',),
        'D33X_DEMO_MMC': ('vendor_demo_mmc',),
    }),
}


def check_asset(manifest_path, manifest, variable):
    if variable not in manifest:
        raise ValueError('missing asset in firmware manifest')
    asset = manifest[variable]
    image = (manifest_path.parent / asset['path']).resolve(strict=True)
    for field in ('sdk_revision', 'defconfig', 'conversion'):
        if not isinstance(asset[field], str) or not asset[field].strip():
            raise ValueError(f'{field} must be a non-empty string')
    sha256 = hashlib.sha256()
    with image.open('rb') as image_file:
        for block in iter(lambda: image_file.read(1024 * 1024), b''):
            sha256.update(block)
    digest = sha256.hexdigest()
    if digest != asset['sha256']:
        raise ValueError(f'SHA-256 mismatch for {image}: {digest}')
    print(f"{variable} {digest} {asset['sdk_revision']} {asset['defconfig']} "
          f"({asset['conversion']})", flush=True)
    return str(image)


def run_tests(source, build, arch, family, cases, env):
    test_dir = source / 'tests' / 'functional'
    env.update(QEMU_TEST_QEMU_BINARY=str(build / f'qemu-system-{arch}'),
               MESON_BUILD_ROOT=str(build),
               PYTHONPATH=os.pathsep.join(map(str, (source / 'python', test_dir))))
    env.pop('QEMU_TEST_PRECACHE', None)
    command = [build / 'pyvenv' / 'bin' / 'python3',
               test_dir / arch / f'test_artinchip_{family}.py', *cases]
    with subprocess.Popen(command, env=env, stdout=subprocess.PIPE,
                          text=True, start_new_session=True) as process:
        try:
            output, _ = process.communicate(timeout=600)
        except (subprocess.TimeoutExpired, KeyboardInterrupt):
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            output, _ = process.communicate()
            print(output, end='', flush=True)
            raise
    print(output, end='', flush=True)
    passed = re.findall(r'^ok \d+\b.*$', output, re.MULTILINE)
    return (process.returncode == 0 and len(passed) == len(cases)
            and all('# SKIP' not in line.upper() for line in passed))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('manifest', type=Path)
    parser.add_argument('--family', action='append', choices=PROFILES)
    args = parser.parse_args()
    try:
        manifest = json.loads(args.manifest.read_text())
    except (OSError, ValueError) as error:
        parser.error(str(error))

    source = Path(__file__).resolve().parents[1]
    build = args.build.resolve()
    failures = []
    for family in args.family or PROFILES:
        arch, test_class, profiles = PROFILES[family]
        for asset_name, tests in profiles.items():
            variable = f'QEMU_TEST_{asset_name}'
            try:
                env = dict(os.environ)
                env[variable] = check_asset(args.manifest, manifest, variable)
                cases = [f'{test_class}.test_{test}' for test in tests]
                if not run_tests(source, build, arch, family, cases, env):
                    failures.append(f'{variable}: failed, skipped or missing test')
            except (KeyError, TypeError, ValueError, OSError,
                    subprocess.TimeoutExpired) as error:
                failures.append(f'{variable}: {error}')

    for failure in failures:
        print(failure, file=sys.stderr)
    return bool(failures)


if __name__ == '__main__':
    raise SystemExit(main())
