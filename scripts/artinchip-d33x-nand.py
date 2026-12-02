#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

"""Import an SDK d33x_demo_nand AIC.FW image as a QEMU W25N01GV backend."""

import argparse
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib


PAGE = 2048
BLOCK = 128 * 1024
FLASH = 128 * 1024 * 1024
HEADER = struct.Struct('<8s64s64s64s64sI64s7I')
META = struct.Struct('<8s64s64s4I64s64s')
IDENTITY = (b'AIC.FW', b'd33x', b'demo_nand_page_2k_block_128k',
            b'spi-nand', b'P=2K,B=128K')


def read_payloads(image, targets):
    with image.open('rb') as source:
        contents = memoryview(source.read(FLASH + 1))
    if not HEADER.size <= len(contents) <= FLASH:
        raise ValueError('unexpected container size')
    (magic, platform, product, _, media, controller, organization,
     meta_start, meta_size, data_start, data_size, extension, _, _) = (
        HEADER.unpack_from(contents))
    identity = tuple(field.rstrip(b'\0') for field in
                     (magic, platform, product, media, organization))
    if identity != IDENTITY or controller != 0 or extension:
        raise ValueError('expected a stock Demo NAND 2 KiB/128 KiB image')
    if (meta_start != PAGE or meta_size % 512 or
            meta_start + meta_size != data_start or
            data_start + data_size != len(contents)):
        raise ValueError('invalid container layout')

    payloads = {}
    for entry in range(meta_start, data_start, 512):
        (record, name, partition, offset, size, crc, _, _, filename) = (
            META.unpack_from(contents, entry))
        if record.rstrip(b'\0') != b'META':
            raise ValueError('invalid component record')
        name = name.rstrip(b'\0').decode('ascii')
        if not name.startswith('image.target.'):
            continue
        key = name.removeprefix('image.target.')
        if key not in targets or key in payloads:
            raise ValueError(f'unexpected or duplicate component {name}')
        target = targets[key]
        if (partition.rstrip(b'\0') != ';'.join(target['part']).encode() or
                filename.rstrip(b'\0') != target['file'].encode() or
                offset < data_start or (offset - data_start) % PAGE or
                not 0 < size <= target['part_size'] or
                offset + size > len(contents)):
            raise ValueError(f'invalid layout for {name}')
        data = contents[offset:offset + size]
        if zlib.crc32(data) != crc:
            raise ValueError(f'CRC mismatch for {name}')
        payloads[key] = data

    for key, target in targets.items():
        if 'required' in target['attr'] and key not in payloads:
            raise ValueError(f'missing required component {key}')
    return payloads


def build_ubi(ubinize, staging, partition, volumes):
    config = staging / f'{partition}.cfg'
    image = staging / f'{partition}.ubi'
    entries = []
    for index, (name, size, path) in enumerate(volumes):
        entries.extend([f'[{name}]', 'mode=ubi', f'vol_id={index}',
                        'vol_type=dynamic', f'vol_name={name}',
                        'vol_alignment=1'])
        if path:
            entries.append(f'image={path}')
        if size == '-':
            entries.append('vol_flags=autoresize')
        else:
            entries.append(f'vol_size={size}')
    config.write_text('\n'.join(entries) + '\n', encoding='ascii')
    subprocess.run([ubinize, '-o', image, '-m', str(PAGE), '-p', str(BLOCK),
                    '-s', str(PAGE), '-Q', str(zlib.crc32(partition.encode())),
                    config], check=True)
    return image.read_bytes()


def convert(sdk_path, image, output, ubinize):
    if output.exists():
        raise FileExistsError(f'output already exists: {output}')
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(sdk_path / 'tools/scripts'))
    import mk_image as sdk

    board = sdk_path / 'target/d33x/demo_nand/image_cfg.json'
    config = sdk.parse_image_cfg(str(board))
    targets = config['image']['target']
    partitions = config['spi-nand']['partitions']
    offset = 0
    for partition in partitions.values():
        size = partition['size']
        size = FLASH - offset if size == '-' else sdk.size_str_to_int(size)
        if size <= 0 or size % BLOCK or offset + size > FLASH:
            raise ValueError('invalid SDK partition geometry')
        partition['offset'] = offset
        partition['length'] = size
        offset += size
    for target in targets.values():
        target['file'] = target['file'].replace('*', '_page_2k_block_128k')
        primary = target['part'][0].split(':')[0]
        target['part_size'] = partitions[primary]['length']
    payloads = read_payloads(image, targets)

    with tempfile.TemporaryDirectory(prefix='.demo-nand-', dir=output.parent) as tmp:
        staging = Path(tmp)
        spl = targets['spl']
        spl['filesize'] = len(payloads['spl'])
        (staging / spl['file']).write_bytes(payloads['spl'])
        with tempfile.TemporaryFile(dir=staging) as table:
            if sdk.img_gen_page_table(table, config, tmp + '/'):
                raise ValueError('SDK could not build the AICP table')
            table.seek(0)
            page_table = table.read(PAGE)
            if len(page_table) != PAGE:
                raise ValueError('incomplete AICP page table')

        media = bytearray(b'\xff') * FLASH
        media[:PAGE] = page_table
        ubi_files = {}
        for key, data in payloads.items():
            for name in targets[key]['part']:
                if ':' in name:
                    path = staging / targets[key]['file']
                    path.write_bytes(data)
                    ubi_files[name] = path
                    continue
                part = partitions[name]
                start = part['offset'] + (PAGE if key == 'spl' else 0)
                if start + len(data) > part['offset'] + part['length']:
                    raise ValueError(f'component overflows partition {name}')
                media[start:start + len(data)] = data
        for name, part in partitions.items():
            volumes = [(volume, attrs['size'], ubi_files.get(f'{name}:{volume}'))
                       for volume, attrs in part.get('ubi', {}).items()]
            if not any(path for _, _, path in volumes):
                continue
            data = build_ubi(ubinize, staging, name, volumes)
            if len(data) > part['length']:
                raise ValueError(f'UBI image overflows partition {name}')
            start = part['offset']
            media[start:start + len(data)] = data

        packed = staging / 'nand.raw'
        with packed.open('wb') as nand:
            for start in range(0, FLASH, PAGE):
                nand.write(media[start:start + PAGE])
                nand.write(b'\xff' * 64)
        output.hardlink_to(packed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sdk', type=Path)
    parser.add_argument('image', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--ubinize', type=Path)
    args = parser.parse_args()
    sdk_path = args.sdk.resolve()
    ubinize = args.ubinize or (
        sdk_path / 'output/d33x_demo_nand/host/sbin/ubinize')
    try:
        convert(sdk_path, args.image, args.output, ubinize)
    except (ImportError, OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'{parser.prog}: {error}\n')


if __name__ == '__main__':
    main()
