"""Turns a PDF or image into pictures Claude can read, and lifts the text a PDF carries.

Run through `celine_import.py view`, which gives it a Python that has pypdfium2 and Pillow.
"""
import ctypes
import json
import math
import re
import sys
from pathlib import Path

OVERVIEW = 1600        # long side of a whole-page picture, and the frame "at" is measured in
TILE, OVERLAP = 1400, 200
PDF_SCALE = 300 / 72   # close-ups at 300 dpi
MAX_PIXELS = 80e6
REF = re.compile(r"(?:R|C|L|D|Q|TR|T|V|U|IC|VR|RV|P|SW|S|J|CR|ZD)\d{1,4}[A-Za-z]?")


def words_of(page, width, height):
    """[text, x, y] for every word, centred, in a `width` x `height` picture of the page."""
    import pypdfium2.raw as raw

    text = page.get_textpage()
    x_out, y_out = ctypes.c_int(), ctypes.c_int()

    def on_picture(x, y):
        # Through PDFium, so a rotated or cropped page lands where it is drawn. Ten times
        # over, because it answers in whole pixels.
        raw.FPDF_PageToDevice(page, 0, 0, width * 10, height * 10, 0, x, y, x_out, y_out)
        return x_out.value / 10, y_out.value / 10

    words, letters, boxes = [], "", []

    def finish():
        nonlocal letters, boxes
        if letters:
            xs, ys = [b[0] for b in boxes] + [b[2] for b in boxes], [b[1] for b in boxes] + [b[3] for b in boxes]
            words.append([letters, round((min(xs) + max(xs)) / 2), round((min(ys) + max(ys)) / 2)])
        letters, boxes = "", []

    for i in range(text.count_chars()):
        letter = text.get_text_range(i, 1)
        if not letter.strip():
            finish()
            continue
        if not letter.isprintable() or "\ue000" <= letter <= "\uf8ff" or letter == "\ufffd":
            continue  # a font with no real characters behind it
        left, bottom, right, top = text.get_charbox(i)
        (ax, ay), (bx, by) = on_picture(left, top), on_picture(right, bottom)
        box = min(ax, bx), min(ay, by), max(ax, bx), max(ay, by)
        if boxes:
            last = boxes[-1]
            size = max(box[2] - box[0], box[3] - box[1], last[2] - last[0], last[3] - last[1], 1)
            gap = max(box[0] - last[2], last[0] - box[2], box[1] - last[3], last[1] - box[3])
            if gap > 0.8 * size:
                finish()
        letters += letter
        boxes.append(box)
    finish()
    return words


def cut_tiles(picture, frame, folder, stem):
    """Overlapping close-ups, leaving out blank ones."""
    from PIL import ImageStat

    width, height = picture.size
    step = TILE - OVERLAP
    columns, rows = (max(1, math.ceil((n - OVERLAP) / step)) for n in (width, height))
    tiles = []
    for row in range(rows):
        for column in range(columns):
            x = max(0, min(column * step, width - TILE))
            y = max(0, min(row * step, height - TILE))
            tile = picture.crop((x, y, min(width, x + TILE), min(height, y + TILE)))
            if ImageStat.Stat(tile.convert("L")).stddev[0] < 1.5:
                continue
            path = folder / f"{stem}-r{row + 1}c{column + 1}.png"
            tile.save(path)
            tiles.append(f"  {path.name}: page x {x / frame:.0f}-{(x + tile.width) / frame:.0f}, "
                         f"y {y / frame:.0f}-{(y + tile.height) / frame:.0f}")
    return tiles


def parse_pages(text, count):
    pages = []
    for piece in text.split(","):
        first, _, last = piece.strip().partition("-")
        if not first.isdigit() or last and not last.isdigit():
            sys.exit(f"ERROR: cannot read the page range '{text}'; write it as 3 or 2-4 or 1,5")
        pages += range(int(first), int(last or first) + 1)
    if any(not 1 <= p <= count for p in pages):
        sys.exit(f"ERROR: this file has pages 1 to {count}")
    return list(dict.fromkeys(pages))


def view(source, folder, wanted):
    from PIL import Image

    source, folder = Path(source), Path(folder)
    if not source.is_file():
        sys.exit(f"ERROR: no such file: {source}")
    is_pdf = source.open("rb").read(1024).find(b"%PDF-") >= 0
    document = None
    if is_pdf:
        import pypdfium2 as pdfium
        try:
            document = pdfium.PdfDocument(str(source))
        except pdfium.PdfiumError as e:
            sys.exit(f"ERROR: cannot open {source.name}: {str(e).rstrip(".")}. If it has a password, save a copy without one.")
        count = len(document)
    else:
        count = 1
    folder.mkdir(parents=True, exist_ok=True)
    pages = parse_pages(wanted, count) if wanted else list(range(1, count + 1))
    close = bool(wanted) or count == 1
    print(f"{source.name}: {count} page{'s' if count > 1 else ''}. Pictures in {folder}")

    for number in pages:
        stem = f"page-{number}"
        for old in folder.glob(f"{stem}-r*c*.png") if close else ():
            old.unlink()
        words = []
        if is_pdf:
            page = document[number - 1]
            points = page.get_size()
            small = OVERVIEW / max(points)
            words = words_of(page, round(points[0] * small), round(points[1] * small))
            large = min(PDF_SCALE, math.sqrt(MAX_PIXELS / (points[0] * points[1])))
            picture = page.render(scale=max(small, large) if close else small).to_pil().convert("RGB")
        else:
            try:
                picture = Image.open(source)
                picture.load()
            except OSError as e:
                sys.exit(f"ERROR: {source.name} is neither a PDF nor an image that can be read: {e}")
            if picture.mode in ("RGBA", "LA", "P"):  # transparent drawings are black on nothing
                picture = picture.convert("RGBA")
                picture = Image.alpha_composite(Image.new("RGBA", picture.size, "white"), picture)
            picture = picture.convert("RGB")
        frame = max(picture.size) / OVERVIEW
        overview = picture.resize([max(1, round(n / frame)) for n in picture.size], Image.Resampling.LANCZOS)
        overview.save(folder / f"{stem}.png")
        (folder / f"{stem}-text.json").write_text(json.dumps(
            {"page": number, "size": overview.size, "words": words}, ensure_ascii=False))

        refs = {w[0] for w in words if REF.fullmatch(w[0])}
        kind = "no text layer (a scan)" if not words else f"{len(words)} words, {len(refs)} part refs"
        opening = " ".join(w[0] for w in words)[:70]
        print(f"{stem}.png: {kind}" + (f": {opening}" if opening else "") if is_pdf else f"{stem}.png")
        if close:
            if min(picture.size) < 900 and not is_pdf:  # small images read better enlarged
                picture = picture.resize([n * 2 for n in picture.size], Image.Resampling.LANCZOS)
                frame *= 2
            print("\n".join(cut_tiles(picture, frame, folder, stem)))
    if not close:
        print("Find the schematic in these, then cut close-ups of it with --page N")


if __name__ == "__main__":
    view(sys.argv[1], sys.argv[2], sys.argv[3])
