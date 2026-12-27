# SPDX-License-Identifier: GPL-3.0-or-later
"""What a LampSmart Pro lamp, its app and its remote say and hear, by way of
the firmware's own codec, which test/host/test_lamp.c checks."""
import ctypes
import subprocess
import tempfile
from pathlib import Path

BLE = Path(__file__).resolve().parents[2] / "components" / "nb_ble"
OPS = ["none", "pair", "on", "off", "levels", "night"]


class Sender(ctypes.Structure):
    _fields_ = [("kind", ctypes.c_uint8), ("index", ctypes.c_uint8), ("tx", ctypes.c_uint8), ("id", ctypes.c_uint32)]


class Light(ctypes.Structure):
    _fields_ = [("op", ctypes.c_int), ("cold", ctypes.c_uint8), ("warm", ctypes.c_uint8)]


with tempfile.TemporaryDirectory() as d:
    lib = d + "/lamp.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O1", "-I", BLE / "include", "-I", BLE.parents[1] / "test/host", "-o", lib, BLE / "src/lamp_codec.c", "-lm"], check=True)
    C = ctypes.CDLL(lib)
C.lamp_encode.restype = ctypes.c_size_t
C.lamp_decode.restype = ctypes.c_bool
C.lamp_decode.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p]


def encode(kind, id, tx, op, cold=0, warm=0, index=0):
    out = ctypes.create_string_buffer(31)
    n = C.lamp_encode(out, ctypes.byref(Sender(kind, index, tx, id)), ctypes.byref(Light(OPS.index(op), cold, warm)))
    return out.raw[:n]


def decode(adv):
    """(kind, id, index, op, cold, warm), or None"""
    s, light = Sender(), Light()
    if not C.lamp_decode(adv, len(adv), ctypes.byref(s), ctypes.byref(light)):
        return None
    return s.kind, s.id, s.index, OPS[light.op], light.cold, light.warm
