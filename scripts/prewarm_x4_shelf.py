#!/usr/bin/env python3
"""Prepare CrossPoint's shelf XTG files while the SD card is on the computer."""

import argparse
import io
import json
import os
import posixpath
import re
import struct
import tempfile
from pathlib import Path
from urllib.parse import unquote, urlsplit
from xml.etree import ElementTree
from zipfile import BadZipFile, ZipFile

from PIL import Image, ImageDraw, ImageFont, ImageOps


XTG = struct.Struct("<4sHHBBIQ")
MANGA_EXTENSIONS = {".xtc", ".xtch"}
BOOK_EXTENSIONS = MANGA_EXTENSIONS | {".epub", ".txt", ".md"}
SCREEN_SIZES = {(480, 800), (800, 480)}
STACK_SOURCE = Path(__file__).resolve().parents[1] / "src/images/ComicStack.h"


def device_path_hash(path):
    # libstdc++ _Hash_bytes on the 32-bit little-endian ESP32 (MurmurHash2).
    data = path.encode("utf-8")
    multiplier, mask = 0x5BD1E995, 0xFFFFFFFF
    result = 0xC70F6907 ^ len(data)
    whole = len(data) & ~3
    for (word,) in struct.iter_unpack("<I", data[:whole]):
        word = (word * multiplier) & mask
        word = ((word ^ (word >> 24)) * multiplier) & mask
        result = ((result * multiplier) & mask) ^ word
    if whole < len(data):
        result = ((result ^ int.from_bytes(data[whole:], "little")) * multiplier) & mask
    result = ((result ^ (result >> 13)) * multiplier) & mask
    return result ^ (result >> 15)


def cache_for(root, book):
    kind = "xtc" if book.suffix.lower() in MANGA_EXTENSIONS else "epub"
    key = device_path_hash("/" + book.relative_to(root).as_posix())
    return root / ".crosspoint" / f"{kind}_{key}"


def valid_xtg(path):
    if not path.is_file():
        return False
    with path.open("rb") as file:
        header = file.read(XTG.size)
        if len(header) != XTG.size:
            return False
        magic, width, height, mode, compression, size, _ = XTG.unpack(header)
        return (magic == b"XTG\0" and (width, height) in SCREEN_SIZES and mode == compression == 0
                and size == (width + 7) // 8 * height and path.stat().st_size == XTG.size + size)


def unpack_gray_pairs(packed, count, palette):
    table = [bytes(palette[(byte >> shift) & 3] for shift in (6, 4, 2, 0)) for byte in range(256)]
    return b"".join(table[byte] for byte in packed)[:count]


def read_composed_bmp(path):
    if not path.is_file():
        return None
    bmp = path.read_bytes()
    if len(bmp) < 70 or bmp[:2] != b"BM":
        return None
    offset, dib_size, width, signed_height, planes, bpp, compression = struct.unpack_from("<IIiiHHI", bmp, 10)
    height = abs(signed_height)
    stride = (width * 2 + 31) // 32 * 4
    palette_offset = 14 + dib_size
    if ((width, height) not in SCREEN_SIZES or planes != 1 or bpp != 2 or compression != 0
            or dib_size < 40 or offset < palette_offset + 16 or len(bmp) < offset + height * stride):
        return None
    palette = [(29*b + 150*g + 77*r) >> 8
               for b, g, r, _ in struct.iter_unpack("BBBB", bmp[palette_offset:palette_offset + 16])]
    order = range(height) if signed_height < 0 else reversed(range(height))
    rows = [unpack_gray_pairs(bmp[offset + y*stride:offset + (y+1)*stride], width, palette) for y in order]
    return Image.frombytes("L", (width, height), b"".join(rows))


def read_manga_cover(book):
    with book.open("rb") as file:
        header = file.read(48)
        if len(header) != 48 or header[:4] not in {b"XTC\0", b"XTCH"} or header[6:8] == b"\0\0":
            raise ValueError("invalid XTC header")
        file.seek(struct.unpack_from("<Q", header, 24)[0])
        offset, _, table_width, table_height = struct.unpack("<QIHH", file.read(16))
        file.seek(offset)
        magic, width, height, mode, compression, size, _ = XTG.unpack(file.read(XTG.size))
        if (mode != 0 or compression != 0 or not 0 < width <= 2048 or not 0 < height <= 3072
                or (width, height) != (table_width, table_height)):
            raise ValueError("invalid manga cover dimensions or encoding")
        if magic == b"XTG\0" and size == (width + 7) // 8 * height:
            return Image.frombytes("1", (width, height), file.read(size)).convert("L")
        col_stride = (height + 7) // 8
        plane_size = width * col_stride
        if magic != b"XTH\0" or size != 2 * plane_size:
            raise ValueError("invalid manga cover size or format")
        payload = file.read(size)
        if len(payload) != size:
            raise ValueError("truncated manga cover")
    gray = bytearray(width * height)
    levels = (255, 85, 170, 0)
    for y in range(height):
        shift = 7 - y % 8
        for x in range(width):
            index = (width - 1 - x) * col_stride + y // 8
            first = (payload[index] >> shift) & 1
            second = (payload[index + plane_size] >> shift) & 1
            gray[y * width + x] = levels[2 * first + second]
    return Image.frombytes("L", (width, height), bytes(gray))


def gray_image(blob):
    with Image.open(blob) as image:
        return image.convert("L")


def zip_relative(base, href):
    return posixpath.normpath(posixpath.join(posixpath.dirname(base), unquote(urlsplit(href).path)))


def read_epub_package(archive):
    container = ElementTree.fromstring(archive.read("META-INF/container.xml"))
    rootfile = container.find(".//{*}rootfile")
    if rootfile is None:
        raise ValueError("EPUB has no package document")
    opf_path = rootfile.attrib["full-path"]
    return opf_path, ElementTree.fromstring(archive.read(opf_path))


def read_epub_cover(book):
    with ZipFile(book) as archive:
        opf_path, package = read_epub_package(archive)
        cover_id = next((meta.get("content") for meta in package.findall(".//{*}meta")
                         if meta.get("name") == "cover"), None)
        for item in package.findall(".//{*}manifest/{*}item"):
            if not item.get("media-type", "").startswith("image/"):
                continue
            if item.get("id") == cover_id or "cover-image" in item.get("properties", "").split():
                return gray_image(io.BytesIO(archive.read(zip_relative(opf_path, item.attrib["href"]))))
        for ref in package.findall(".//{*}guide/{*}reference"):
            if ref.get("type") != "cover":
                continue
            page_path = zip_relative(opf_path, ref.attrib["href"])
            page = ElementTree.fromstring(archive.read(page_path))
            for element in page.iter():
                source = element.get("src") if element.tag.endswith("}img") else None
                if element.tag.endswith("}image"):
                    source = element.get("{http://www.w3.org/1999/xlink}href") or element.get("href")
                if source:
                    return gray_image(io.BytesIO(archive.read(zip_relative(page_path, source))))
    raise ValueError("EPUB has no supported cover image")


def read_book_cover(book):
    extension = book.suffix.lower()
    if extension in MANGA_EXTENSIONS:
        return read_manga_cover(book)
    if extension == ".epub":
        return read_epub_cover(book)
    for stem in (book.stem, "cover", "Cover", "COVER"):
        for ext in (".bmp", ".jpg", ".jpeg", ".png", ".BMP", ".JPG", ".JPEG", ".PNG"):
            candidate = book.with_name(stem + ext)
            if candidate.is_file():
                return gray_image(candidate)
    raise ValueError("no companion cover image")


def stack_image():
    text = STACK_SOURCE.read_text()
    width = int(re.search(r"kComicStackWidth = (\d+)", text)[1])
    height = int(re.search(r"kComicStackHeight = (\d+)", text)[1])
    payload = bytes(int(byte, 16) for byte in re.findall(r"0x[\da-fA-F]{2}", text))
    return Image.frombytes("L", (width, height), unpack_gray_pairs(payload, width * height, (0, 85, 170, 255)))


def compose_shelf(cover, stack):
    landscape = cover.width >= cover.height
    width, height = (800, 480) if landscape else (480, 800)
    # Same strip thickness as stackStripHeight() on the X4.
    strip = stack.height * 8 // 19
    size = (width - strip, height) if landscape else (width, height - strip)
    result = Image.new("L", (width, height))
    image = ImageOps.fit(cover, size, Image.Resampling.LANCZOS, centering=(0.5, 0.5 if landscape else 0))
    result.paste(image)
    if landscape:
        stack = stack.transpose(Image.Transpose.ROTATE_90)
        result.paste(stack.resize((strip, height), Image.Resampling.NEAREST), (size[0], 0))
    else:
        result.paste(stack.resize((width, strip), Image.Resampling.NEAREST), (0, size[1]))
    return result


def encode_xtg(image):
    width, height = image.size
    source = image.tobytes()
    stride = (width + 7) // 8
    packed = bytearray(stride * height)
    current, following, third = ([0] * (width + 4) for _ in range(3))
    for y in range(height):
        source_row, dest_row = y * width, y * stride
        for x in range(width):
            i = x + 2
            adjusted = min(255, max(0, source[source_row + x] + current[i]))
            white = adjusted >= 128
            if white:
                packed[dest_row + x // 8] |= 0x80 >> (x % 8)
            error = (adjusted - (255 if white else 0)) >> 3
            current[i + 1] += error
            current[i + 2] += error
            following[i - 1] += error
            following[i] += error
            following[i + 1] += error
            third[i] += error
        current, following, third = following, third, [0] * (width + 4)
    return XTG.pack(b"XTG\0", width, height, 0, 0, len(packed), 0) + packed


def fanned_strip(covers, size):
    width, height = size
    result = Image.new("L", size, 72)
    # Each booklet extends behind the current cover. Paint the lowest one first.
    for index in reversed(range(len(covers))):
        angle, left, bottom = ((3, -8, 57), (-3, 16, 106))[index]
        cover = covers[index]
        if cover.width >= cover.height:
            cover = cover.transpose(Image.Transpose.ROTATE_270)
        face = ImageOps.fit(cover, (width - 12, 290), Image.Resampling.LANCZOS)
        card = Image.new("LA", (face.width + 4, face.height + 8), (22, 255))
        card.paste(face, (2, 2))
        edge = ImageDraw.Draw(card)
        edge.line((2, face.height + 2, face.width + 1, face.height + 2), fill=(226, 255))
        edge.line((3, face.height + 4, face.width, face.height + 4), fill=(148, 255))
        card = card.rotate(angle, Image.Resampling.BICUBIC, expand=True)
        result.paste(card, (left, bottom - card.height), card.getchannel("A"))
    return result


def replace_strip(image, strip):
    landscape = image.width >= image.height
    if landscape:
        strip = strip.transpose(Image.Transpose.ROTATE_90)
    x = image.width - strip.width if landscape else 0
    y = 0 if landscape else image.height - strip.height
    image.paste(strip, (x, y))


def encode_indexed_bmp(image):
    width, height = image.size
    stride = (width * 2 + 31) // 32 * 4
    size = stride * height
    header = struct.pack("<2sI4xIIiiHHIIiiII", b"BM", 70 + size, 70, 40, width, -height,
                         1, 2, 0, size, 2835, 2835, 4, 4)
    palette = b"".join(bytes((gray, gray, gray, 0)) for gray in (0, 85, 170, 255))
    levels = image.point(lambda gray: (gray + 42) // 85).tobytes()
    rows = bytearray(size)
    for y in range(height):
        row = levels[y * width:(y + 1) * width]
        for x in range(0, width, 4):
            a, b, c, d = row[x:x + 4]
            rows[y * stride + x // 4] = a << 6 | b << 4 | c << 2 | d
    return header + palette + rows


def cover_palette():
    palette = Image.new("P", (1, 1))
    palette.putpalette([0] * 3 + [85] * 3 + [170] * 3 + [255] * 3 + [255] * 756)
    return palette


def update_fanned_stacks(root, books, directories, backup):
    candidates = {}
    for book in books:
        candidates.setdefault(book.parent, []).append(book)
    covers = {}
    for book in books:
        try:
            covers[book] = read_book_cover(book)
        except (OSError, ValueError, KeyError, struct.error, BadZipFile, ElementTree.ParseError) as error:
            print(f"{book.relative_to(root)}: {error}")
    strip_height = stack_image().height * 8 // 19
    updated = failed = 0

    for book, directory in zip(books, directories):
        group = candidates[book.parent]
        index = group.index(book)
        following = group[index + 1:] + group[:index]
        neighbors = [covers[neighbor] for neighbor in following if neighbor in covers][:2]
        if not neighbors or book not in covers:
            continue
        try:
            strip = fanned_strip(neighbors, (480, strip_height))
            # Quantize just the new artwork so the existing main cover retains its pixels.
            gray_strip = strip.convert("RGB").quantize(palette=cover_palette()).convert("L")
            shelf = directory / "cover_shelf.bmp"
            target = directory / "cover_shelf_v1.xtg"
            sleep_paths = sorted(directory.glob("cover_*_stack2*.bmp"))
            if book.suffix.lower() not in MANGA_EXTENSIONS:
                default_sleep = directory / "cover_original_stack2_land.bmp"
                if default_sleep not in sleep_paths and covers[book].width >= covers[book].height:
                    sleep_paths.append(default_sleep)

            image = read_composed_bmp(shelf)
            if image is None:
                image = compose_shelf(covers[book], stack_image())
            old_xtg = None
            if valid_xtg(target):
                old_xtg = target.read_bytes()
                if XTG.unpack_from(old_xtg)[1:3] != image.size:
                    old_xtg = None
            replace_strip(image, gray_strip)
            publish_with_backup(root, backup, shelf, encode_indexed_bmp(image))
            encoded = encode_xtg(image)
            if old_xtg is not None:
                width, height = image.size
                original = Image.frombytes("1", image.size, old_xtg[XTG.size:])
                fresh = Image.frombytes("1", image.size, encoded[XTG.size:])
                box = (width - strip_height, 0, width, height) if width > height else (
                    0, height - strip_height, width, height)
                original.paste(fresh.crop(box), box[:2])
                encoded = old_xtg[:XTG.size] + original.tobytes()
            publish_with_backup(root, backup, target, encoded)
            if not valid_xtg(target):
                raise ValueError("written XTG failed validation")
            for path in sleep_paths:
                sleep = read_composed_bmp(path)
                if sleep is None:
                    if path.exists() or image.size != (800, 480):
                        raise ValueError(f"unsupported sleep cache: {path.name}")
                    sleep = image.copy()
                if sleep.size == (800, 480) and covers[book].width < covers[book].height:
                    raise ValueError(f"unsupported sideways sleep cover: {path.name}")
                replace_strip(sleep, gray_strip)
                publish_with_backup(root, backup, path, encode_indexed_bmp(sleep))
                if read_composed_bmp(path) is None:
                    raise ValueError("written sleep BMP failed validation")
            updated += 1
            print(f"Fanned stack {book.relative_to(root)}")
        except (OSError, ValueError) as error:
            failed += 1
            print(f"{book.relative_to(root)}: {error}")
    print(f"{updated} fanned stacks updated, {failed} failed")
    return 1 if failed or not updated else 0


def publish(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".shelf-", delete=False) as file:
        temporary = Path(file.name)
        try:
            file.write(data)
            file.flush()
            os.fsync(file.fileno())
            file.close()
            os.replace(temporary, path)
        finally:
            temporary.unlink(missing_ok=True)


def publish_with_backup(root, backup, path, data):
    if backup is not None and path.is_file():
        original = backup / path.relative_to(root)
        if not original.exists():
            publish(original, path.read_bytes())
    publish(path, data)


def fill_cover(cover, size, shift_left=0):
    # X4 EPUB exports may already contain white padding inside the image.
    # Allow for small compression artifacts along the boundary of that padding.
    artwork = cover.point(lambda gray: 255 if gray < 248 else 0).getbbox()
    if artwork is not None:
        cover = cover.crop(artwork)
    landscape = size[0] > size[1]
    if landscape:
        cover = cover.transpose(Image.Transpose.ROTATE_270)
        size = size[::-1]
    overflow = cover.width * size[1] / cover.height - size[0]
    center_x = min(1, max(0, 0.5 + shift_left / overflow)) if overflow > 0 else 0.5
    image = ImageOps.fit(cover, size, Image.Resampling.LANCZOS, centering=(center_x, 0.5))
    return image.transpose(Image.Transpose.ROTATE_90) if landscape else image


def perry_issue_number(book):
    with ZipFile(book) as archive:
        _, package = read_epub_package(archive)
    for title in package.findall("./{*}metadata/{*}title"):
        match = re.match(r"^\s*([0-9]+)\s*[-–]", title.text or "")
        if match:
            return match[1]
    match = re.match(r"^([0-9]+)\s*[-–]", book.name)
    if match:
        return match[1]
    raise ValueError("Perry Rhodan issue number missing")


def add_issue_number(image, number):
    landscape = image.width > image.height
    if landscape:
        image = image.transpose(Image.Transpose.ROTATE_270)
    draw = ImageDraw.Draw(image)
    right = image.width - 1
    draw.rectangle((right - 147, 28, right, 77), fill=255, outline=0, width=2)
    font = ImageFont.load_default(size=28)
    draw.text((right - 73, 52), number, fill=0, font=font, anchor="mm", stroke_width=1)
    return image.transpose(Image.Transpose.ROTATE_90) if landscape else image


def update_full_covers(root, books, directories, backup, shift_left, perry_layout=False):
    settings_path = root / ".crosspoint/settings.json"
    settings = json.loads(settings_path.read_text())
    sleep_landscape = settings.get("sleepScreenCoverRotation", 0) in (1, 3)
    updated = failed = 0
    for book, directory in zip(books, directories):
        try:
            cover = read_book_cover(book)
            landscape = cover.width >= cover.height
            size = (800, 480) if landscape else (480, 800)
            if perry_layout and book.parent.name != "Perry_Rhodan":
                image = ImageOps.pad(cover, size, Image.Resampling.LANCZOS, color=255)
            else:
                image = fill_cover(cover, size, shift_left)
                if perry_layout:
                    image = add_issue_number(image, perry_issue_number(book))
            gray = image.convert("RGB").quantize(palette=cover_palette()).convert("L")
            bmp = encode_indexed_bmp(gray)
            outputs = [
                (directory / "cover_shelf.bmp", bmp),
                (directory / "cover_shelf_v1.xtg", encode_xtg(image)),
            ]
            if book.suffix.lower() not in MANGA_EXTENSIONS:
                sleep_bmp = bmp
                if landscape != sleep_landscape:
                    rotation = Image.Transpose.ROTATE_90 if sleep_landscape else Image.Transpose.ROTATE_270
                    sleep_bmp = encode_indexed_bmp(gray.transpose(rotation))
                suffix = "_land" if sleep_landscape else ""
                for mode in ("original", "legacy_v2"):
                    crop = "" if perry_layout else "_crop"
                    outputs.append((directory / f"cover_{mode}{crop}{suffix}.bmp", sleep_bmp))
            for path, data in outputs:
                publish_with_backup(root, backup, path, data)
            updated += 1
            print(f"Full cover {book.relative_to(root)}")
        except (OSError, ValueError, KeyError, struct.error, BadZipFile, ElementTree.ParseError) as error:
            failed += 1
            print(f"{book.relative_to(root)}: {error}")
    if updated and not failed:
        settings["sleepScreenCoverMode"] = 0 if perry_layout else 1
        publish_with_backup(root, backup, settings_path, json.dumps(settings, ensure_ascii=False).encode("utf-8"))
    print(f"{updated} full covers updated, {failed} failed")
    return 1 if failed or not updated else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sd_root", type=Path, help="mounted CrossPoint SD card")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--check", action="store_true", help="report missing or invalid caches without writing")
    modes.add_argument("--fanned-stack", action="store_true", help="replace the strip with neighboring covers")
    modes.add_argument("--fill-cover", action="store_true", help="fill the X4 shelf and EPUB sleep screen")
    modes.add_argument("--perry-layout", action="store_true", help="fit whole covers and crop only numbered Perry Rhodan covers")
    parser.add_argument("--backup-dir", type=Path, help="save original caches when replacing the strip")
    parser.add_argument("--folder", help="only process books in this SD card folder")
    parser.add_argument("--shift-left", type=int, default=0, help="move full-cover artwork left in upright pixels")
    args = parser.parse_args()
    if args.shift_left and not args.fill_cover:
        parser.error("--shift-left requires --fill-cover")
    root = args.sd_root.resolve()
    if not root.is_dir():
        parser.error(f"not a directory: {root}")
    books = [book for folder in sorted(root.iterdir()) if folder.is_dir() and not folder.name.startswith(".")
             for book in sorted(folder.iterdir(), key=lambda path: [
                 int(part) if part.isdigit() else part.casefold() for part in re.split(r"([0-9]+)", path.name)])
             if book.is_file() and not book.name.startswith(".")
             and book.suffix.lower() in BOOK_EXTENSIONS]
    if args.folder:
        books = [book for book in books if book.parent.name == args.folder]
    directories = [cache_for(root, book) for book in books]
    if len(set(directories)) != len(directories):
        parser.error("two books share a firmware cache key")
    if args.fill_cover or args.perry_layout:
        return update_full_covers(root, books, directories, args.backup_dir, args.shift_left, args.perry_layout)
    if args.fanned_stack:
        return update_fanned_stacks(root, books, directories, args.backup_dir)
    stack = None
    existing = built = failed = 0
    for book, directory in zip(books, directories):
        target = directory / "cover_shelf_v1.xtg"
        try:
            if valid_xtg(target):
                existing += 1
                continue
            if args.check:
                raise ValueError("XTG cache missing or invalid")
            image = read_composed_bmp(directory / "cover_shelf.bmp")
            if image is None:
                if stack is None:
                    stack = stack_image()
                image = compose_shelf(read_book_cover(book), stack)
            publish(target, encode_xtg(image))
            if not valid_xtg(target):
                raise ValueError("written XTG failed validation")
            built += 1
            print(f"Prepared {book.relative_to(root)}")
        except (OSError, ValueError, KeyError, struct.error, BadZipFile, ElementTree.ParseError) as error:
            failed += 1
            print(f"{book.relative_to(root)}: {error}")
    print(f"{len(books)} shelf books: {existing} cached, {built} prepared, {failed} unavailable")
    return 1 if failed or not books else 0


if __name__ == "__main__":
    raise SystemExit(main())
