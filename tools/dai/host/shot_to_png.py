#!/usr/bin/env python3
"""Turn dai_host's headless screenshots (DAI_HOST_SHOT_EVERY) into PNG files.

Each shot-NNN.raw is a 16-byte header - "DAIS", width, height, VkFormat, all
little-endian 32-bit - then the front buffer's rows, tightly packed.

usage: shot_to_png.py shot-000.raw [...]   (writes shot-000.png next to each)

A shot is the front buffer as the title drew it, before the display gamma ramp that the
console (and Xenia's presenter) applies on the way to the screen. When shot-NNN.ramp
(the title's 256-entry ramp, 256 little-endian words of 10-bit blue, green, red) sits
next to it, shot-NNN-ramp.png is written too: the picture as the screen shows it.
"""

import os

import struct
import sys
import zlib

VK_FORMAT_R8G8B8A8_UNORM = 37
VK_FORMAT_B8G8R8A8_UNORM = 44
VK_FORMAT_A2R10G10B10_UNORM_PACK32 = 58
VK_FORMAT_A2B10G10R10_UNORM_PACK32 = 64
VK_FORMAT_R16G16B16A16_UNORM = 91
VK_FORMAT_R16G16B16A16_SFLOAT = 97


def to_rgb(data, width, height, vk_format):
    out = bytearray()
    if vk_format in (VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM):
        for y in range(height):
            out.append(0)
            row = data[y * width * 4:(y + 1) * width * 4]
            for x in range(width):
                r, g, b = row[x * 4], row[x * 4 + 1], row[x * 4 + 2]
                if vk_format == VK_FORMAT_B8G8R8A8_UNORM:
                    r, b = b, r
                out += bytes((r, g, b))
    elif vk_format in (VK_FORMAT_A2R10G10B10_UNORM_PACK32,
                       VK_FORMAT_A2B10G10R10_UNORM_PACK32):
        for y in range(height):
            out.append(0)
            for (v,) in struct.iter_unpack("<I", data[y * width * 4:(y + 1) * width * 4]):
                lo, mid, hi = v & 1023, (v >> 10) & 1023, (v >> 20) & 1023
                r, b = (hi, lo) if vk_format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 else (lo, hi)
                out += bytes((r >> 2, mid >> 2, b >> 2))
    elif vk_format == VK_FORMAT_R16G16B16A16_UNORM:
        for y in range(height):
            out.append(0)
            for r, g, b, _ in struct.iter_unpack("<4H", data[y * width * 8:(y + 1) * width * 8]):
                out += bytes((r >> 8, g >> 8, b >> 8))
    elif vk_format == VK_FORMAT_R16G16B16A16_SFLOAT:
        for y in range(height):
            out.append(0)
            for r, g, b, _ in struct.iter_unpack("<4e", data[y * width * 8:(y + 1) * width * 8]):
                out += bytes(max(0, min(255, int(c * 255 + 0.5))) for c in (r, g, b))
    else:
        raise SystemExit(f"VkFormat {vk_format} not handled")
    return bytes(out)


def write_png(path, width, height, rows):
    def chunk(kind, body):
        return (struct.pack(">I", len(body)) + kind + body +
                struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(rows, 6)))
        f.write(chunk(b"IEND", b""))


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    for raw in sys.argv[1:]:
        with open(raw, "rb") as f:
            data = f.read()
        magic, width, height, vk_format = struct.unpack_from("<4I", data)
        if magic != 0x53494144:
            raise SystemExit(f"{raw}: not a dai_host shot")
        png = raw[:-4] + ".png" if raw.endswith(".raw") else raw + ".png"
        rows = to_rgb(data[16:], width, height, vk_format)
        write_png(png, width, height, rows)
        print(f"{png}: {width}x{height}, VkFormat {vk_format}")
        ramp_path = raw[:-4] + ".ramp" if raw.endswith(".raw") else raw + ".ramp"
        if os.path.exists(ramp_path):
            with open(ramp_path, "rb") as f:
                words = struct.unpack("<256I", f.read(1024))
            # Per channel, index = the 8-bit value, entry = 10 bits (red +20, green +10,
            # blue +0).
            tables = [bytes(min(255, ((w >> shift) & 1023) >> 2) for w in words)
                      for shift in (20, 10, 0)]
            out = bytearray(rows)
            stride = 1 + width * 3
            for y in range(height):
                for i in range(y * stride + 1, (y + 1) * stride, 3):
                    out[i] = tables[0][out[i]]
                    out[i + 1] = tables[1][out[i + 1]]
                    out[i + 2] = tables[2][out[i + 2]]
            ramp_png = png[:-4] + "-ramp.png"
            write_png(ramp_png, width, height, bytes(out))
            print(f"{ramp_png}: with the title's gamma ramp")


if __name__ == "__main__":
    main()
