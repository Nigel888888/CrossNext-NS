"""Build the 12 user-supplied Apps icons as 1-bit 40x40 freeink::Icons.

The source PNGs came from the clipboard on 2026-11-30. They are copied into
assets_local/app-menu-icons-v18 with semantic stems, then packed by the same
pipeline that generates the rest of the navigation art. A separate namespace
keeps these distinct from the stock AppMenuIcons.h entries, so apps that share
a stock icon (Transfer/Wallpapers, Agenda/Calendar, Browse/Notes) can each get
their own artwork without disturbing the others.
"""
from pathlib import Path

from PIL import Image

from generate_home import ROOT, generate

CLIP = Path(r"C:\Users\Administrator\.workbuddy\clipboard-images")
DEST = ROOT / "assets_local" / "app-menu-icons-v18"
OUT = ROOT / "src" / "apps_local" / "ui" / "AppIconsV18.h"

# stem -> (clipboard file, optional crop box applied before packing)
SOURCES = {
    # v20: four more user-supplied replacements. Checkerboard backgrounds are
    # dropped by the default 180 threshold; Pomodoro carries a light watermark.
    "FileTransfer": ("clipboard-2026-11-30T10-51-52-468Z-cd05ee9e.png", None),
    "BrowseFiles": ("clipboard-2026-11-30T10-51-52-470Z-8e8f4ae4.png", None),
    "TodoList": ("clipboard-2026-11-30T04-34-11-277Z-ef2f7030.png", None),
    "Notes": ("clipboard-2026-11-30T04-34-11-279Z-1071ba90.png", None),
    "Pomodoro": ("clipboard-2026-11-30T10-51-52-467Z-ab6eb69b.png", None),
    "Wallpapers": ("clipboard-2026-11-30T04-34-11-283Z-3fac1e86.png", None),
    "Quotes": ("clipboard-2026-11-30T04-34-11-285Z-d72470f1.png", None),
    "Agenda": ("clipboard-2026-11-30T04-34-11-286Z-3cd778be.png", None),
    "Calendar": ("clipboard-2026-11-30T04-34-11-287Z-b1615ce1.png", None),
    "Clock": ("clipboard-2026-11-30T10-51-52-465Z-e840ca7e.png", None),
    "Flashcards": ("clipboard-2026-11-30T04-34-11-289Z-82c0cb33.png", None),
    # v19: user replaced the Words artwork with a clean black fountain-pen nib.
    # The JPG carries a light checkerboard background; threshold 180 drops it.
    "Words": ("clipboard-2026-11-30T08-04-40-500Z-127d1745.jpg", None),
    "Plugins": ("clipboard-2026-11-30T04-34-11-292Z-7f185699.png", None),
    # v20b: three more user-supplied replacements; default 180 drops the
    # checkerboard and the navy calculator still reads as solid black.
    "Focus": ("clipboard-2026-11-30T10-58-59-586Z-5c1d4e0d.png", None),
    "Counter": ("clipboard-2026-11-30T10-58-59-588Z-2ac0970e.png", None),
    "Calculator": ("clipboard-2026-11-30T10-58-59-590Z-fa92eeda.png", None),
}

# Per-source binarisation thresholds. Stock-photo watermarks are mid-gray; a
# lower cutoff drops them while keeping the pure-black glyph.
THRESHOLDS = {"Flashcards": 100, "Pomodoro": 100}


def main():
    DEST.mkdir(parents=True, exist_ok=True)
    for stem, (name, crop) in SOURCES.items():
        src = CLIP / name
        if not src.exists():
            raise SystemExit("missing source image: " + str(src))
        image = Image.open(src).convert("RGBA")
        if crop:
            image = image.crop(crop)
        image.save(DEST / (stem + ".png"))
        print("PREPARED", stem, image.size)
    generate(DEST, OUT, namespace="appicons_v18", sizes=(40,), inset=6, thresholds=THRESHOLDS)
    print("WROTE", OUT, OUT.stat().st_size)


if __name__ == "__main__":
    main()
