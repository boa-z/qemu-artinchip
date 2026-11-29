#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

"""Run the Demo88 NAND importer from the artinchip-flash checkout."""

import os
from pathlib import Path
import runpy


if __name__ == '__main__':
    checkout = Path(os.environ.get('ARTINCHIP_FLASH_DIR') or
                    Path(__file__).resolve().parents[2] / 'artinchip-flash')
    importer = checkout / 'tools/artinchip-demo88-image.py'
    if not importer.is_file():
        raise SystemExit('Set ARTINCHIP_FLASH_DIR to the artinchip-flash '
                         'checkout containing tools/artinchip-demo88-image.py')
    runpy.run_path(str(importer), run_name='__main__')
