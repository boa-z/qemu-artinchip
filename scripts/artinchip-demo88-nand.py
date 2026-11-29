#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

"""Convert a stock Demo88 AIC.FW image to a W25N01GV backend."""

import argparse
from pathlib import Path
import struct
import sys
import tempfile
import zlib


PAGE_SIZE = 2048
OOB = b'\xff' * 64
FLASH_SIZE = 128 * 1024 * 1024
META_SIZE = 512
HEADER = struct.Struct('<8s64s64s64s64sI64s4I')
COMPONENT = struct.Struct('<8s64s32sII20s5I64s64s')


def extract_targets(image, targets, staging):
    with image.open('rb') as source:
        contents = memoryview(source.read(FLASH_SIZE + 1))
    if not HEADER.size <= len(contents) <= FLASH_SIZE:
        raise ValueError('unexpected container size')

    header = HEADER.unpack_from(contents)
    (magic, platform, product, _version, media, controller, organization,
     meta_start, meta_size, data_start, data_size) = header
    identity = tuple(field.rstrip(b'\0') for field in
                     (magic, platform, product, media, organization))
    if identity != (b'AIC.FW', b'd13x', b'demo88-nand_page_2k_block_128k',
                    b'spi-nand', b'P=2K,B=128K'):
        raise ValueError('expected a D13x Demo88 NAND 2 KiB/128 KiB container')
    if (controller != 0 or meta_start != PAGE_SIZE or meta_size % META_SIZE or
            meta_start + meta_size != data_start or
            data_start + data_size != len(contents)):
        raise ValueError('invalid container layout')

    seen = set()
    saved = {}
    for meta_offset in range(meta_start, data_start, META_SIZE):
        entry = COMPONENT.unpack_from(contents, meta_offset)
        (record, name, partition, part_offset, part_size, device, device_id,
         offset, size, crc, _ram, _attributes, filename) = entry
        if record.rstrip(b'\0') != b'META':
            raise ValueError('invalid component magic')
        name = name.rstrip(b'\0').decode('ascii')
        if not name.startswith('image.target.'):
            continue
        key = name.removeprefix('image.target.')
        if key not in targets or key in seen:
            raise ValueError(f'unexpected or duplicate component {name}')
        seen.add(key)
        component = targets[key]
        if (device.rstrip(b'\0') != b'spi-nand' or device_id != 0 or
                partition.rstrip(b'\0') != component['part'][0].encode() or
                part_offset != component['part_offset'] or
                part_size != component['part_size'] or offset < data_start or
                (offset - data_start) % PAGE_SIZE or
                not 0 < size <= part_size or offset + size > len(contents)):
            raise ValueError(f'invalid layout for {name}')
        path = component['file']
        if Path(path).name != path or filename.rstrip(b'\0') != path.encode():
            raise ValueError(f'unexpected filename for {name}')
        payload = contents[offset:offset + size]
        if zlib.crc32(payload) != crc:
            raise ValueError(f'CRC mismatch for {name}')
        if path in saved:
            if saved[path] != payload:
                raise ValueError(f'different payloads for {path}')
        else:
            saved[path] = payload

    for key, component in targets.items():
        if 'required' in component['attr'] and key not in seen:
            raise ValueError(f'missing required component {key}')
    for path, payload in saved.items():
        (staging / path).write_bytes(payload)


def convert(sdk_path, image, output):
    if output.exists():
        raise FileExistsError(f'output already exists: {output}')
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(sdk_path / 'tools/scripts'))
    import mk_image as sdk

    board = sdk_path / 'target/d13x/demo88-nand/pack/image_cfg.json'
    config = sdk.parse_image_cfg(board)
    config['image']['updater'].clear()
    parent = output.parent
    with tempfile.TemporaryDirectory(prefix='.demo88-', dir=parent) as tmp:
        staging = Path(tmp)
        datadir = tmp + '/'
        if sdk.img_get_part_size(config, datadir):
            raise ValueError('invalid SDK board partition configuration')
        extract_targets(image, config['image']['target'], staging)
        if sdk.img_get_fwc_file_size(config, datadir):
            raise ValueError('required firmware component is missing')
        with tempfile.TemporaryFile(dir=staging) as burner:
            if sdk.img_gen_page_table(burner, config, datadir):
                raise ValueError('cannot construct the NAND page table')
            if sdk.img_write_fwc_file_to_binfile(
                    burner, config, datadir,
                    part_table_file=staging / 'partitions.bin'):
                raise ValueError('cannot construct the burner image')
            if burner.seek(0, 2) != FLASH_SIZE:
                raise ValueError('unexpected NAND image size')
            burner.seek(0)
            packed = staging / 'nand.raw'
            with packed.open('wb') as nand:
                for page in iter(lambda: burner.read(PAGE_SIZE), b''):
                    nand.write(page + OOB)
            output.hardlink_to(packed)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sdk', type=Path, help='Luban-Lite SDK checkout')
    parser.add_argument('image', type=Path, help='SDK production .img file')
    parser.add_argument('output', type=Path, help='new raw NAND backend')
    options = parser.parse_args()
    try:
        convert(options.sdk.resolve(), options.image, options.output)
    except (ImportError, OSError, ValueError) as error:
        parser.exit(1, f'{parser.prog}: {error}\n')
