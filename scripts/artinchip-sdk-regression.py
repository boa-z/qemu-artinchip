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
import tempfile


PROFILES = {
    'd12p': ('riscv32', 'ArtInChipD126', {
        'D126_NOR': ('vendor_nor_reset',),
    }),
    'd12x': ('riscv32', 'ArtInChipDemo68', {
        'D12X_NOR': ('sdk_original_pbp', 'sdk_nor_backup_pbp',
                     'sdk_corrupt_pbp', 'sdk_display', 'sdk_nor',
                     'sdk_sd_card'),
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


def sha256_file(image):
    sha256 = hashlib.sha256()
    with image.open('rb') as image_file:
        for block in iter(lambda: image_file.read(1024 * 1024), b''):
            sha256.update(block)
    return sha256.hexdigest()


def asset_metadata(asset):
    metadata = {field: asset[field] for field in
                ('sdk_repo', 'sdk_revision', 'defconfig', 'conversion')}
    for field, value in metadata.items():
        if not isinstance(value, str) or not value.strip():
            raise ValueError(f'{field} must be a non-empty string')
    if not re.fullmatch(r'[0-9a-f]{40}', metadata['sdk_revision']):
        raise ValueError('sdk_revision must be a full Git commit ID')
    return metadata


def asset_filename(arch, variable):
    return f"{arch}-{variable.removeprefix('QEMU_TEST_').lower()}.raw"


def check_asset(manifest_path, manifest, arch, variable):
    if variable not in manifest:
        raise ValueError('missing asset in firmware manifest')
    asset = manifest[variable]
    metadata = asset_metadata(asset)
    filename = asset_filename(arch, variable)
    if asset['path'] != filename:
        raise ValueError(f'expected canonical asset name {filename}')
    image = manifest_path.parent.resolve() / filename
    if image.is_symlink() or not image.is_file() or image.stat().st_size == 0:
        raise ValueError(f'missing, empty or non-regular raw image {image}')
    if type(asset['size']) is not int or image.stat().st_size != asset['size']:
        raise ValueError(f'size mismatch for {image}')
    digest = sha256_file(image)
    if digest != asset['sha256']:
        raise ValueError(f'SHA-256 mismatch for {image}: {digest}')
    print(f"{variable} {digest} "
          f"{metadata['sdk_repo']}@{metadata['sdk_revision']} "
          f"{metadata['defconfig']} ({metadata['conversion']})", flush=True)
    return str(image)


def package_assets(spec_path, spec, output, families):
    assets = {}
    for family in families:
        arch, _, profiles = PROFILES[family]
        for profile in profiles:
            variable = f'QEMU_TEST_{profile}'
            entry = spec[variable]
            metadata = asset_metadata(entry)
            source = (spec_path.parent / entry['path']).resolve(strict=True)
            if not source.is_file() or source.stat().st_size == 0:
                raise ValueError(f'{source} must be a non-empty regular file')
            filename = asset_filename(arch, variable)
            assets[variable] = (source, metadata, filename)

    output = output.resolve()
    if output.exists():
        raise FileExistsError(f'{output} already exists')
    with tempfile.TemporaryDirectory(dir=output.parent) as temporary:
        staging = Path(temporary) / 'release'
        staging.mkdir()
        manifest = {}
        for variable, (source, metadata, filename) in assets.items():
            compressed = staging / f'{filename}.zst'
            digest = sha256_file(source)
            size = source.stat().st_size
            subprocess.run(['zstd', '-q', '-19', '-T1', '-o', compressed,
                            '--', source], check=True)
            with subprocess.Popen(['zstd', '-qdc', '--', compressed],
                                  stdout=subprocess.PIPE) as process:
                packed_hash = hashlib.file_digest(process.stdout, 'sha256')
                if process.wait() or packed_hash.hexdigest() != digest:
                    raise ValueError(f'{source} changed during packaging')
            manifest[variable] = dict(metadata, path=filename, sha256=digest,
                                      size=size)
        manifest_path = staging / 'firmware-manifest.json'
        manifest_path.write_text(json.dumps(manifest, indent=2, sort_keys=True)
                                 + '\n', encoding='utf-8')
        staging.rename(output)
    print(f'{sha256_file(output / manifest_path.name)}  {manifest_path.name}')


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
    expected = sorted(f'test_artinchip_{family}.{case}' for case in cases)
    results = re.findall(r'^(?:ok\b|not ok\b).*$', output, re.MULTILINE)
    passed = re.findall(r'^ok (\d+) (\S+)[ \t]*$', output, re.MULTILINE)
    plans = re.findall(r'^1\.\..*$', output, re.MULTILINE)
    return (process.returncode == 0 and len(results) == len(passed)
            and sorted(name for _, name in passed) == expected
            and [number for number, _ in passed] ==
                [str(number) for number in range(1, len(cases) + 1)]
            and [plan.rstrip() for plan in plans] == [f'1..{len(cases)}']
            and not re.search(r'^Bail out!', output, re.MULTILINE))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path,
                        help='QEMU build directory, or --pack output directory')
    parser.add_argument('manifest', type=Path)
    parser.add_argument('--family', action='append', choices=PROFILES)
    parser.add_argument('--pack', action='store_true',
                        help='package SDK-built raw images from the input JSON')
    args = parser.parse_args()
    try:
        manifest = json.loads(args.manifest.read_text(encoding='utf-8'))
        if not isinstance(manifest, dict):
            raise ValueError('manifest must be a JSON object')
        if args.pack:
            package_assets(args.manifest, manifest, args.build,
                           args.family or PROFILES)
            return 0
    except (KeyError, TypeError, OSError, ValueError,
            subprocess.CalledProcessError) as error:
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
                env[variable] = check_asset(args.manifest, manifest, arch,
                                            variable)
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
