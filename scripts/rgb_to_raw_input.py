#!/usr/bin/env python3
"""Convert an RGB image file to raw input data for the roundview stitcher."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path


SUPPORTED_FORMATS = {"nv12", "nv21", "rgb888", "bgr888"}


def load_input_shape_from_toml(path: Path, section: str) -> dict[str, object]:
    try:
        import tomllib
    except ImportError:
        tomllib = None

    if tomllib is not None:
        with path.open("rb") as handle:
            doc = tomllib.load(handle)

        if section not in doc:
            raise SystemExit(f"section [{section}] was not found in {path}")

        shape = doc[section]
    else:
        shape = load_simple_toml_section(path, section)

    return {
        "width": int(shape["width"]),
        "height": int(shape["height"]),
        "width_stride": int(shape.get("width_stride", shape["width"])),
        "height_stride": int(shape.get("height_stride", shape["height"])),
        "format": str(shape["format"]).lower(),
    }


def load_simple_toml_section(path: Path, section: str) -> dict[str, object]:
    values: dict[str, object] = {}
    in_section = False

    for raw_line in path.read_text(encoding="utf-8").splitlines():
        line = raw_line.split("#", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            in_section = line[1:-1].strip() == section
            continue
        if not in_section or "=" not in line:
            continue

        key, value = line.split("=", 1)
        key = key.strip()
        value = value.strip().strip('"').strip("'")
        if key in {"width", "height", "width_stride", "height_stride"}:
            values[key] = int(value)
        elif key == "format":
            values[key] = value

    if not values:
        raise SystemExit(f"section [{section}] was not found in {path}")
    return values


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Convert a normal RGB image to raw nv12/nv21/rgb888/bgr888 input data."
    )
    parser.add_argument("image", type=Path, help="source image path, for example front.png")
    parser.add_argument("output", type=Path, help="output raw frame path, for example frames/front.nv12")
    parser.add_argument("--config", type=Path, help="optional TOML config; reads [input] by default")
    parser.add_argument("--section", default="input", help="TOML section to read when --config is used")
    parser.add_argument("--width", type=int, help="valid image width")
    parser.add_argument("--height", type=int, help="valid image height")
    parser.add_argument("--width-stride", type=int, help="image width stride in pixels")
    parser.add_argument("--height-stride", type=int, help="image height stride in rows")
    parser.add_argument("--format", choices=sorted(SUPPORTED_FORMATS), help="output raw pixel format")
    parser.add_argument(
        "--resize",
        action="store_true",
        help="resize the source image to width x height instead of requiring an exact size match",
    )
    return parser.parse_args()


def merge_shape(args: argparse.Namespace) -> dict[str, object]:
    shape: dict[str, object] = {}
    if args.config is not None:
        shape.update(load_input_shape_from_toml(args.config, args.section))

    if args.width is not None:
        shape["width"] = args.width
    if args.height is not None:
        shape["height"] = args.height
    if args.width_stride is not None:
        shape["width_stride"] = args.width_stride
    if args.height_stride is not None:
        shape["height_stride"] = args.height_stride
    if args.format is not None:
        shape["format"] = args.format.lower()

    missing = [name for name in ("width", "height", "format") if name not in shape]
    if missing:
        raise SystemExit("missing required shape fields: " + ", ".join(missing))

    shape.setdefault("width_stride", shape["width"])
    shape.setdefault("height_stride", shape["height"])
    shape["format"] = str(shape["format"]).lower()
    return shape


def validate_shape(shape: dict[str, object]) -> tuple[int, int, int, int, str]:
    width = int(shape["width"])
    height = int(shape["height"])
    width_stride = int(shape["width_stride"])
    height_stride = int(shape["height_stride"])
    fmt = str(shape["format"]).lower()

    if fmt not in SUPPORTED_FORMATS:
        raise SystemExit(f"unsupported format: {fmt}")
    if width <= 0 or height <= 0 or width_stride <= 0 or height_stride <= 0:
        raise SystemExit("width, height, width_stride, and height_stride must be positive")
    if width_stride < width or height_stride < height:
        raise SystemExit("width_stride/height_stride must be greater than or equal to width/height")
    if fmt in {"nv12", "nv21"} and (width % 2 != 0 or height % 2 != 0 or height_stride % 2 != 0):
        raise SystemExit("nv12/nv21 require even width, height, and height_stride")

    return width, height, width_stride, height_stride, fmt


def load_rgb_image(path: Path, width: int, height: int, resize: bool):
    try:
        from PIL import Image
    except ImportError as exc:
        raise SystemExit("Pillow is required. Install it with: python3 -m pip install pillow") from exc

    image = Image.open(path).convert("RGB")
    if image.size == (width, height):
        return image
    if resize:
        resampling = getattr(Image, "Resampling", Image).BILINEAR
        return image.resize((width, height), resampling)
    raise SystemExit(
        f"image size is {image.size[0]}x{image.size[1]}, expected {width}x{height}; pass --resize to resize"
    )


def write_rgb888_or_bgr888(image, output: Path, width_stride: int, height_stride: int, fmt: str) -> None:
    width, height = image.size
    src = image.tobytes()
    row_bytes = width * 3
    dst_row_bytes = width_stride * 3

    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("wb") as handle:
        for row in range(height_stride):
            if row < height:
                line = src[row * row_bytes : (row + 1) * row_bytes]
                if fmt == "bgr888":
                    swapped = bytearray(row_bytes)
                    for col in range(width):
                        src_index = col * 3
                        swapped[src_index] = line[src_index + 2]
                        swapped[src_index + 1] = line[src_index + 1]
                        swapped[src_index + 2] = line[src_index]
                    line = bytes(swapped)
                handle.write(line)
                handle.write(bytes(dst_row_bytes - row_bytes))
            else:
                handle.write(bytes(dst_row_bytes))


def write_yuv420sp(image, output: Path, width_stride: int, height_stride: int, fmt: str) -> None:
    width, height = image.size
    ycbcr = image.convert("YCbCr")
    src = ycbcr.tobytes()

    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("wb") as handle:
        for row in range(height_stride):
            if row < height:
                y_line = bytearray(width)
                for col in range(width):
                    y_line[col] = src[(row * width + col) * 3]
                handle.write(y_line)
                handle.write(bytes(width_stride - width))
            else:
                handle.write(bytes(width_stride))

        for row in range(height_stride // 2):
            if row < height // 2:
                uv_line = bytearray(width)
                for col in range(0, width, 2):
                    cb_sum = 0
                    cr_sum = 0
                    for dy in (0, 1):
                        for dx in (0, 1):
                            index = (((row * 2 + dy) * width) + col + dx) * 3
                            cb_sum += src[index + 1]
                            cr_sum += src[index + 2]
                    cb = cb_sum // 4
                    cr = cr_sum // 4
                    if fmt == "nv12":
                        uv_line[col] = cb
                        uv_line[col + 1] = cr
                    else:
                        uv_line[col] = cr
                        uv_line[col + 1] = cb
                handle.write(uv_line)
                handle.write(bytes(width_stride - width))
            else:
                handle.write(bytes(width_stride))


def expected_bytes(width_stride: int, height_stride: int, fmt: str) -> int:
    if fmt in {"nv12", "nv21"}:
        return width_stride * height_stride * 3 // 2
    return width_stride * height_stride * 3


def main() -> int:
    args = parse_args()
    shape = merge_shape(args)
    width, height, width_stride, height_stride, fmt = validate_shape(shape)
    image = load_rgb_image(args.image, width, height, args.resize)

    if fmt in {"nv12", "nv21"}:
        write_yuv420sp(image, args.output, width_stride, height_stride, fmt)
    else:
        write_rgb888_or_bgr888(image, args.output, width_stride, height_stride, fmt)

    size = args.output.stat().st_size
    expected = expected_bytes(width_stride, height_stride, fmt)
    print(f"wrote {args.output}: format={fmt}, size={size}, expected={expected}")
    if size != expected:
        raise SystemExit("output size mismatch")
    return 0


if __name__ == "__main__":
    sys.exit(main())
