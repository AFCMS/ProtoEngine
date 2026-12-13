#!/usr/bin/env python3
"""Bake a linear equirectangular EXR into a mipmapped HDR KTX2 cubemap."""

import argparse
from array import array
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


# KTX2/Vulkan face order and top-left texture coordinates. s and t run from
# -1 to +1 across each face. In world space +Y is up and -Z is panorama center.
FACES = (
    lambda s, t: (1, -t, -s),
    lambda s, t: (-1, -t, s),
    lambda s, t: (s, 1, t),
    lambda s, t: (s, -1, -t),
    lambda s, t: (s, -t, 1),
    lambda s, t: (-s, -t, -1),
)


def read_panorama(source):
    metadata = subprocess.check_output([
        "ffprobe", "-v", "error", "-select_streams", "v:0",
        "-show_entries", "stream=codec_name,width,height", "-of", "json", source,
    ])
    streams = json.loads(metadata).get("streams", [])
    if not streams or streams[0].get("codec_name") != "exr":
        raise ValueError("Expected an OpenEXR image")
    frame = streams[0]
    width, height = frame["width"], frame["height"]
    if width != 2 * height or height < 2:
        raise ValueError("Expected a 2:1 equirectangular panorama")
    data = subprocess.check_output([
        "ffmpeg", "-v", "error", "-i", source, "-map", "0:v:0", "-frames:v", "1",
        "-pix_fmt", "gbrpf32le", "-f", "rawvideo", "pipe:1",
    ])
    if len(data) != width * height * 3 * 4:
        raise ValueError("Unexpected panorama frame size")
    pixels = array("f")
    pixels.frombytes(data)
    if sys.byteorder != "little":
        pixels.byteswap()
    return memoryview(pixels), width, height


def project_face(pixels, width, height, size, direction):
    # FFmpeg stores contiguous G, B and R planes. Filter in scene-linear light.
    plane = width * height
    planes = (pixels[2 * plane :], pixels[:plane], pixels[plane : 2 * plane])
    face = array("f", [0]) * (size * size * 3)
    coords = [(2 * i + 1) / size - 1 for i in range(size)]
    for row, t in enumerate(coords):
        for column, s in enumerate(coords):
            x, y, z = direction(s, t)
            u = (math.atan2(x, -z) / math.tau + 0.5) * width - 0.5
            v = (0.5 - math.atan2(y, math.hypot(x, z)) / math.pi) * height - 0.5
            v = min(max(v, 0), height - 1)
            x0, y0 = math.floor(u), math.floor(v)
            fx, fy = u - x0, v - y0
            x0, x1 = x0 % width, (x0 + 1) % width
            top, bottom = y0 * width, min(y0 + 1, height - 1) * width
            for channel, values in enumerate(planes):
                a = values[top + x0] * (1 - fx) + values[top + x1] * fx
                b = values[bottom + x0] * (1 - fx) + values[bottom + x1] * fx
                face[(row * size + column) * 3 + channel] = a * (1 - fy) + b * fy
    return face


def downsample(face, size):
    mip = array("f")
    stride = size * 3
    for row in range(0, size, 2):
        for column in range(0, size, 2):
            start = row * stride + column * 3
            for i in range(start, start + 3):
                mip.append((face[i] + face[i + 3] + face[i + stride] +
                            face[i + stride + 3]) * 0.25)
    return mip


def pack_hdr(face):
    # Unsigned 5-bit exponents with 6, 6, and 5 mantissa bits respectively.
    # Round the half-float mantissas and saturate at the packed format's max.
    half = struct.Struct("<3e")
    bits = struct.Struct("<3H")
    packed = struct.Struct("<I")
    data = bytearray(len(face) // 3 * packed.size)
    for index, (r, g, b) in enumerate(struct.iter_unpack("=3f", face)):
        r, g, b = bits.unpack(half.pack(min(65024, max(0, r)),
                                        min(65024, max(0, g)),
                                        min(64512, max(0, b))))
        r = (r + 7 + ((r >> 4) & 1)) >> 4
        g = (g + 7 + ((g >> 4) & 1)) >> 4
        b = (b + 15 + ((b >> 5) & 1)) >> 5
        packed.pack_into(data, index * packed.size, r | (g << 11) | (b << 22))
    return data


def convert(source, output, size):
    pixels, width, height = read_panorama(source)
    with tempfile.TemporaryDirectory() as temp:
        levels = [[] for _ in range(size.bit_length())]
        for index, direction in enumerate(FACES):
            face = project_face(pixels, width, height, size, direction)
            for level, files in enumerate(levels):
                path = Path(temp) / f"level{level}-face{index}.raw"
                path.write_bytes(pack_hdr(face))
                files.append(path)
                mip_size = size >> level
                if mip_size > 1:
                    face = downsample(face, mip_size)
        subprocess.run([
            "ktx", "create", "--format", "B10G11R11_UFLOAT_PACK32", "--cubemap",
            "--raw", "--width", str(size), "--height", str(size),
            "--levels", str(len(levels)), "--zstd", "12",
            "--assign-tf", "linear", "--assign-primaries", "bt709",
            "--assign-texcoord-origin", "top-left",
            *(path for files in levels for path in files), output,
        ], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--face-size", type=int, default=512)
    args = parser.parse_args()
    size = args.face_size
    if size < 1 or size & (size - 1):
        parser.error("--face-size must be a positive power of two")
    try:
        convert(args.source.resolve(), args.output.resolve(), size)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Could not convert skybox: {error}\n")


if __name__ == "__main__":
    main()
