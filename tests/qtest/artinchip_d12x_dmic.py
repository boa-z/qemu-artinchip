# SPDX-License-Identifier: GPL-2.0-or-later
"""Inject signed PCM through QEMU's D-Bus audio backend into D12x DMA."""

import faulthandler
import os
from pathlib import Path
import socket
import struct
import sys
import threading
import time
import xml.etree.ElementTree as ET

from gi.repository import Gio, GLib

from artinchip_rtp import vm_run


faulthandler.dump_traceback_later(15, exit=True)
build = Path(sys.argv[1]).resolve()
source = Path(__file__).resolve().parents[2]
interface = 'org.qemu.Display1.AudioInListener'
description = ET.parse(source / 'ui/dbus-display1.xml').getroot()
definition = description.find(f"interface[@name='{interface}']")
info = Gio.DBusNodeInfo.new_for_xml(
    '<node>' + ET.tostring(definition, encoding='unicode') + '</node>')
audio = ('-display', 'dbus,audiodev=probe', '-audiodev',
         'dbus,id=probe,in.fixed-settings=off,in.mixing-engine=off', '-global',
         'artinchip-codec.audiodev=probe')
bus = Gio.bus_get_sync(Gio.BusType.SESSION)
loop = GLib.MainLoop()
worker = threading.Thread(target=loop.run, daemon=True)
worker.start()
codec = 0x18610000
cmu = 0x18020000
dma = 0x10000000
task = 0x40001400
destination = 0x40001200


for channels in (1, 2):
    pcm = [(-0x2321, 0x3fe1), (0x1382, -0x234b),
           (-0x3a61, 0x1553), (0x2412, -0x4317)]
    stream = b''.join(struct.pack('<i', sample << 16)
                      for frame in pcm for sample in frame[:channels])
    reads = []
    formats = []

    def handle(_conn, _sender, _path, _interface, method, args, call):
        args = args.unpack()
        if method == 'Init':
            formats.append(args[1:])
        if method == 'GetAll':
            call.return_value(GLib.Variant('(a{sv})', ({},)))
        elif method == 'Read':
            size = args[1]
            assert size % (4 * channels) == 0, size
            reads.append(size)
            data = (stream * ((size + len(stream) - 1) // len(stream)))[:size]
            call.return_value(GLib.Variant('(ay)', (data,)))
        else:
            call.return_value(GLib.Variant('()', ()))

    with vm_run(build, ('riscv32', 'artinchip-d12x-demo68-nor'),
                extra_args=audio) as vm:
        deadline = time.monotonic() + 5
        while not bus.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus',
                                'org.freedesktop.DBus', 'NameHasOwner',
                                GLib.Variant('(s)', ('org.qemu',)), None,
                                Gio.DBusCallFlags.NONE, 1000).unpack()[0]:
            assert time.monotonic() < deadline
            time.sleep(0.01)
        client, server = socket.socketpair()
        with client, server:
            fds = Gio.UnixFDList.new()
            index = fds.append(server.fileno())
            bus.call_with_unix_fd_list_sync(
                'org.qemu', '/org/qemu/Display1/Audio', 'org.qemu.Display1.Audio',
                'RegisterInListener', GLib.Variant('(h)', (index,)), None,
                Gio.DBusCallFlags.NONE, 3000, fds, None)
            wire = Gio.Socket.new_from_fd(os.dup(client.fileno()))
            peer = Gio.DBusConnection.new_sync(
                wire.connection_factory_create_connection(), None,
                Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT |
                Gio.DBusConnectionFlags.DELAY_MESSAGE_PROCESSING)
            peer.register_object('/org/qemu/Display1/AudioInListener',
                                 info.interfaces[0], handle, None, None)
            peer.start_message_processing()

            gate = (1 << 12) | (1 << 13)
            vm.write(cmu + 0x410, gate)
            vm.write(cmu + 0x830, gate | (1 << 8))
            vm.write(dma, 4)
            mask = (1 << channels) - 1
            vm.write(codec, (1 << 15) | (mask << 6) | (1 << 4) | 6)
            vm.write(codec + 0x30, mask)
            vm.write(codec + 0x38, 1 << 3)
            vm.write(codec + 0x60, 1)
            for index, value in enumerate(((channels << 9) | (1 << 8) | 14,
                                            codec + 0x40, destination,
                                            8 * channels, 0, 0xfffff800)):
                vm.write(task + 4 * index, value)
            vm.write(dma + 0x128, 1 << 2)
            vm.write(dma + 0x108, task)
            vm.write(dma + 0x100, 1)
            vm.step(50_000_000)
            expected_format = (32, True, False, 16000, channels,
                               4 * channels, 64000 * channels, False)
            assert any(reads) and formats == [expected_format], formats
            expected = [sample for frame in pcm for sample in frame[:channels]]
            actual = [vm.cmd(f'readw {destination + 2 * index:#x}')
                      for index in range(len(expected))]
            assert actual == [value & 0xffff for value in expected], (
                actual, expected)
            assert vm.read(codec + 0x44) == len(expected)
            assert vm.cmd('readb 0x20801080') & 1
            print(f'PASS: D12x DMIC 16 kHz, {channels} channel(s), signed PCM and DMA 14')
            vm.qmp('quit')
            assert vm.process.wait(timeout=5) == 0
            peer.close_sync()

loop.quit()
worker.join(timeout=5)
faulthandler.cancel_dump_traceback_later()
