# SPDX-License-Identifier: GPL-3.0-or-later
"""Small, deterministic Battlefield archive reader/writer for the local map builder."""
from pathlib import Path
import ctypes
import ctypes.util
import functools
import os
import struct


@functools.lru_cache
def decoder():
    lib = os.environ.get('OB42_LZO') or ctypes.util.find_library('lzo2')
    if not lib:
        lib = str(Path(__file__).resolve().parents[2] / 'build/android/rfa-lzo.dll')
    fn = ctypes.CDLL(lib).lzo1x_decompress_safe
    fn.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.c_void_p]
    fn.restype = ctypes.c_int
    return fn


class Archive:
    def __init__(self, path):
        self.path = Path(path)
        self.files = {}
        with self.path.open('rb') as f:
            start, self.packed = struct.unpack('<2I', f.read(8))
            f.seek(start)
            toc = f.read()
        at = 4
        for _ in range(struct.unpack_from('<I', toc)[0]):
            n, = struct.unpack_from('<I', toc, at)
            at += 4
            name = toc[at:at+n].decode('latin1').replace('\\', '/').lower()
            at += n
            self.files[name] = struct.unpack_from('<3I', toc, at)
            at += 24

    def read(self, key):
        stored, raw, start = self.files[key.lower()]
        with self.path.open('rb') as f:
            f.seek(start)
            data = f.read(stored)
        if len(data) != stored:
            raise ValueError(f'Short read in {self.path}: {key}')
        if not self.packed or not raw:
            return data[:raw]
        blocks, = struct.unpack_from('<I', data)
        if blocks > len(data) // 12 or raw > 1 << 30:
            raise ValueError('Invalid compressed entry')
        out = bytearray()
        for i in range(blocks):
            size, length, rel = struct.unpack_from('<3I', data, 4+12*i)
            at = 4+12*blocks+rel
            if at+size > stored or length > raw-len(out):
                raise ValueError('Invalid compressed block')
            target = ctypes.create_string_buffer(length)
            actual = ctypes.c_size_t(length)
            if decoder()(data[at:at+size], size, target, ctypes.byref(actual), None) or actual.value != length:
                raise ValueError(f'Bad compressed block in {self.path}: {key}')
            out.extend(target.raw)
        if len(out) != raw:
            raise ValueError('Unexpected raw length')
        return bytes(out)

    def text(self, key):
        return self.read(key).decode('latin1').replace('\r', '')


def write_level(path, files):
    """Identical read-only entries (especially repeated terrain tiles) share payloads."""
    write_archive(path, {'bf1942/Levels/'+path.stem+'/'+relative: data for relative,data in files.items()})


def write_archive(path, files):
    data = bytearray(156)
    table = bytearray(struct.pack('<I', len(files)))
    offsets = {}
    keys = set()
    for relative, item in sorted(files.items()):
        name = relative.encode('latin1')
        if name.lower() in keys or '..' in relative or '\\' in relative:
            raise ValueError(relative)
        keys.add(name.lower())
        if isinstance(item, str):
            item = (item.rstrip()+'\n').replace('\n', '\r\n').encode('latin1')
        if item not in offsets:
            offsets[item] = len(data)
            data.extend(item)
        table += struct.pack('<I', len(name))+name+struct.pack('<6I', len(item), len(item), offsets[item], 0, 0, 0)
    struct.pack_into('<I', data, 0, len(data))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data+table)
