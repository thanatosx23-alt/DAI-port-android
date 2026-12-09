#!/usr/bin/env python3
"""Turn dai_host's headless screenshots (DAI_HOST_SHOT_EVERY) into PNG files.

Each shot-NNN.raw is a 16-byte header - "DAIS", width, height, VkFormat, all
little-endian 32-bit - then the front buffer's rows, tightly packed.

usage: shot_to_png.py shot-000.raw [...]   (writes shot-000.png next to each)
"""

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
        write_png(png, width, height, to_rgb(data[16:], width, height, vk_format))
        print(f"{png}: {width}x{height}, VkFormat {vk_format}")


if __name__ == "__main__":
    main()
