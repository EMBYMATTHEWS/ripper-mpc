"""Draws Ripper's touchscreen: writes skins/ (TUI.json, Q-Links.json, pictures). Needs Pillow.
Run after changing the design, then build:  python plugins/Ripper/gen_skin.py && python tools/build.py plugins/Ripper
Parameter numbers match enum ParamIndex in src/Ripper.cpp."""
import json, pathlib
from PIL import Image, ImageDraw, ImageFont

HERE = pathlib.Path(__file__).resolve().parent
OUT = HERE / "skins"; OUT.mkdir(exist_ok=True)
FONTS = HERE.parents[1] / "tools/fonts"
(VOLUME, SAMPLE, START, START_FINE, END, END_FINE, TRANSPOSE, LINK, STATUS, NOW, VIDEO, OPEN, PLAY, POSITION, GRAB,
 MODE, SLICES, FIRST_PAD, LEARN, PAD, PREV, NEXT, LIST_UP, LIST_DOWN, ROW, TITLE) = range(26)
WAVE, BARS, LEVELS = TITLE + 6, 64, 24
CLEAR = WAVE + BARS
BG, PANEL, BUTTON, LINE, TEXT, MUTED = "#161518", "#232226", "#323137", "#4a4950", "#ffffff", "#a9a8b0"
RED, RED2, DIM = "#e8204f", "#ff8a5c", "#45444b"
S = 3   # supersampling

argb = lambda c: "ff" + c[1:]
def font(size, bold=True):
    name = "TitilliumWeb-SemiBold.ttf" if bold else "TitilliumWeb-Regular.ttf"
    return ImageFont.truetype(str(FONTS / name), size)

# ----- pictures ------------------------------------------------------------------------------------------------
def picture(name, w, h, draw):
    im = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0)); draw(ImageDraw.Draw(im), w * S, h * S)
    im.resize((w, h), Image.LANCZOS).save(OUT / name); return name

def plate(name, w, h, fill, caption="", colour=TEXT, size=28, icon=None, border=None):
    def draw(d, W, H):
        d.rounded_rectangle((0, 0, W - 1, H - 1), 10 * S, fill=fill, outline=border, width=2 * S if border else 0)
        f = font(size * S); tw = d.textlength(caption, font=f) if caption else 0
        iw = int(size * S * 0.9) if icon else 0; gap = 14 * S if icon and caption else 0
        x = (W - tw - iw - gap) / 2; cy = H / 2; r = iw / 2
        if icon == "play": d.polygon([(x, cy - r), (x, cy + r), (x + iw, cy)], fill=colour)
        if icon == "pause": [d.rectangle((x + k * iw * .6, cy - r, x + k * iw * .6 + iw * .35, cy + r), fill=colour) for k in (0, 1)]
        if icon == "dot": d.ellipse((x, cy - r, x + iw, cy + r), fill=colour)
        if icon == "stop": d.rectangle((x, cy - r, x + iw, cy + r), fill=colour)
        if icon in ("left", "right", "up", "down"):
            p = {"left": [(.7, 0), (.2, .5), (.7, 1)], "right": [(.3, 0), (.8, .5), (.3, 1)], "up": [(0, .7), (.5, .2), (1, .7)], "down": [(0, .3), (.5, .8), (1, .3)]}[icon]
            d.line([(x + a * iw, cy - r + b * iw) for a, b in p], fill=colour, width=5 * S, joint="curve")
        if caption: d.text((x + iw + gap, cy), caption, font=f, fill=colour, anchor="lm")
    return picture(name, w, h, draw)

# ----- skin pieces ---------------------------------------------------------------------------------------------
P = lambda n: f"Parameter {n}"
def entry(kind, data, box, handle=None, focus="No", needs=()):
    return {"version": 2, "componentData": {"version": 1, "name": kind.lower(), "type": kind, "data": data},
            "handle remapping": {"version": 1, "map": [{"key": "Data", "value": handle}] if handle else []},
            "bounds": {"version": 2, "acceptsHWFocus": focus, "showWhenDataModelInvalid": "Show", "whenVisible": "Always",
                       "boundsType": "Absolute", "bounds": " ".join(map(str, box)), "additionalInvalidatingHandles": list(needs)}}

def label(box, param, kind="Value", size=28, colour=TEXT, align="left", text=None, bold=False, needs=()):
    data = {"version": 1, "textStyle": {"version": 1, "font": {"version": 1, "name": "Titillium Web", "style": "SemiBold" if bold else "Regular", "height": float(size)},
            "colour": argb(colour), "justification": align + " verticallyCentred", "case": "Original"}, "type": kind, "handleName": "Data"}
    if text is not None: data["text"] = text
    return entry("Label", data, box, P(param), needs=needs)

# An empty picture name crashes the MPC when drawn, so "no picture" is always this transparent one.
NONE = picture("none.png", 8, 8, lambda d, w, h: None)

def panel(box, needs=()):
    return image(box, file=plate(f"panel_{box[2]}x{box[3]}.png", box[2], box[3], PANEL), needs=needs)

def image(box, file, needs=()):
    return entry("Image", {"version": 2, "imageType": "Regular", "colour": "0", "image": file}, box, needs=needs)

def button(box, param, on, off, step=1, steps=1, needs=()):
    return entry("Button", {"version": 2, "onImage": on, "offImage": off, "buttonId": step, "numButtonsInGroup": steps, "handleName": "Data",
                            "gestureBehaviour": "Instant"}, box, P(param), "Yes", needs)

def tap(box, param, name, caption="", icon=None, step=1, steps=1, needs=(), size=28, on=RED, on_caption=None, on_icon=None):
    w, h = box[2:]
    return button(box, param, plate(f"{name}_on.png", w, h, on, caption if on_caption is None else on_caption, size=size, icon=on_icon or icon),
                  plate(f"{name}_off.png", w, h, BUTTON, caption, size=size, icon=icon), step, steps, needs)

def slider(box, param, thumb, glow=NONE, reveal="Normal"):
    data = {"version": 4, "sliderType": "TrackAndThumb", "direction": "Horizontal", "thumbImage": thumb, "thumbTrackVisible": False,
            "revealedImage": glow, "revealType": reveal, "handleName": "Data"}
    return entry("knobRow", {"version": 1, "handleName": "Data"}, box, P(param), "Yes") | {"_slider": (box[2:], data)}

definitions, custom = [], {}
def place(items):
    """Sliders sit in a small component so that touching one also points the Q-Link knobs at it."""
    out = []
    for e in items:
        s = e.pop("_slider", None)
        if s:
            (w, h), data = s; key = json.dumps([w, h, data]); name = custom.get(key)
            if not name:
                name = custom[key] = f"slider{len(custom) + 1}"
                clear = {"version": 1, "colour": "0", "image": ""}
                definitions.append({"key": name, "value": {"version": 2, "actions": [{"version": 1, "onAction": "Mouse Down", "handler": "Q-Link", "handleName": "Data", "additionalData": ""}],
                    "backgroundData": {"version": 1, "focussed": clear, "unfocussed": clear}, "ignoreMousePresses": False, "disableCoarseDataWheel": False,
                    "componentsData": [entry("Slider", data, (0, 0, w, h))]}})
            e["componentData"]["type"] = name
        out.append(e)
    return out

def tab(name, index, items):
    root = {"version": 1, "colour": argb(BG), "image": ""}
    return {"version": 1, "tabName": name, "fnKeyIndex": index, "fnKeySubIndex": 0,
            "componentDefinition": {"version": 2, "actions": [], "backgroundData": {"version": 1, "focussed": root, "unfocussed": root},
                                    "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": place(items)}, "qlinkBoundsData": []}

def fader(x, y, w, param, name, bipolar=False):
    """Name and value over a 48 px tall slider."""
    track = picture(f"track_{w}.png", w, 48, lambda d, W, H: d.rounded_rectangle((8 * S, H / 2 - 3 * S, W - 8 * S, H / 2 + 3 * S), 3 * S, fill=LINE))
    glow = picture(f"glow_{w}.png", w, 48, lambda d, W, H: d.rounded_rectangle((8 * S, H / 2 - 3 * S, W - 8 * S, H / 2 + 3 * S), 3 * S, fill=RED))
    return [label((x + 8, y, w // 2, 30), param, "Name", 24, MUTED), label((x + w // 2, y, w // 2 - 8, 30), param, size=26, align="right"),
            image((x, y + 28, w, 48), file=track), slider((x, y + 28, w, 48), param, thumb, glow, "Bipolar" if bipolar else "Normal")]

def cap(d, W, H): d.rounded_rectangle((2 * S, 6 * S, W - 2 * S, H - 6 * S), 7 * S, fill="#f2f1f4"); d.line((W / 2, 14 * S, W / 2, H - 14 * S), fill=RED, width=3 * S)
thumb = picture("thumb.png", 28, 48, cap)

# ----- SAMPLE page ---------------------------------------------------------------------------------------------
X, W = 32, 1216
BW, BH = W // BARS, 150
strip = Image.new("RGBA", (BW, BH * LEVELS * 3), (0, 0, 0, 0)); d = ImageDraw.Draw(strip)
for t, colour in enumerate((RED, RED2, DIM)):
    for l in range(LEVELS):
        h = max(4, round(BH * (l + 1) / LEVELS)); top = BH * (t * LEVELS + l) + (BH - h) // 2
        d.rounded_rectangle((3, top, BW - 4, top + h - 1), 4, fill=colour)
strip.save(OUT / "wave.png", optimize=True)

def flag(letter):
    def draw(d, W, H):
        d.rounded_rectangle((0, 2 * S, W - 1, H - 2 * S), 7 * S, fill="#f2f1f4")
        d.text((W / 2, H / 2), letter, font=font(24 * S), fill="#161518", anchor="mm")
    return picture(f"flag_{letter}.png", 48, 48, draw)

rail = picture("rail.png", W, 48, lambda d, w, h: d.rounded_rectangle((0, h / 2 - 2 * S, w, h / 2 + 2 * S), 2 * S, fill=LINE))
sample = [
    tap((X, 10, 72, 64), PREV, "prev", icon="left", size=36),
    panel((X + 80, 10, 744, 64)), label((X + 100, 10, 704, 64), SAMPLE, size=36, bold=True),
    tap((X + 832, 10, 120, 64), CLEAR, "clear", "CLEAR", step=1, steps=4, size=26),
    tap((X + 960, 10, 72, 64), NEXT, "next", icon="right", size=36),
    panel((X - 8, 82, W + 16, BH + 12)),
]
sample += [entry("Image", {"version": 2, "imageType": "FilmStrip", "colour": "0", "image": "wave.png", "numFrames": LEVELS * 3, "handleName": "Data"},
                 (X + i * BW, 88, BW, BH), P(WAVE + i)) for i in range(BARS)]
sample += [
    label((X + 1044, 10, 80, 32), START, "Text", 22, MUTED, text="Start"), label((X + 1104, 10, 112, 32), START, size=26, align="right"),
    label((X + 1044, 42, 80, 32), END, "Text", 22, MUTED, text="End"), label((X + 1104, 42, 112, 32), END, size=26, align="right"),
    image((X, 246, W, 48), file=rail), slider((X, 246, W, 48), START, flag("S")),
    image((X, 296, W, 48), file=rail), slider((X, 296, W, 48), END, flag("E")),
]
# CLEAR asks first, over the waveform.
asking = [f"IndexedEnabling/1/4/{P(CLEAR)}"]
sample += [
    panel((X - 8, 82, W + 16, BH + 12), asking),
    label((X + 24, 88, 1168, 40), CLEAR, "Text", 30, text="Clear this sample?", bold=True, needs=asking),
    label((X + 24, 126, 1168, 34), CLEAR, "Text", 24, MUTED, text="Unload keeps the file. Delete erases it from the MPC for good, and projects that use it lose it.", needs=asking),
    tap((X + 24, 168, 380, 66), CLEAR, "unload", "UNLOAD", step=2, steps=4, needs=asking),
    tap((X + 418, 168, 380, 66), CLEAR, "cancel", "CANCEL", step=0, steps=4, needs=asking),
    button((X + 812, 168, 380, 66), CLEAR, plate("delete_on.png", 380, 66, RED, "DELETE FILE"),
           plate("delete_off.png", 380, 66, "#3a1722", "DELETE FILE", colour="#ff6d8e", border=RED), 3, 4, asking),
]
Y = 354
slicing = [f"IndexedEnabling/1/2/{P(MODE)}"]; keys = [f"IndexedEnabling/0/2/{P(MODE)}"]
sample += [tap((X, Y, 176, 56), MODE, "keys", "KEYS", step=0, steps=2), tap((X + 184, Y, 176, 56), MODE, "slice", "SLICE", step=1, steps=2)]
sample += [tap((X + i * 123, Y + 64, 114, 56), SLICES, f"count{n}", str(n), step=i, steps=3, needs=slicing) for i, n in enumerate((4, 8, 16))]
sample += [tap((X, Y + 128, 176, 56), LEARN, "learn", "SET PAD 1", size=26, needs=slicing, on_caption="HIT A PAD"),
           label((X + 192, Y + 128, 180, 56), FIRST_PAD, size=24, colour=MUTED, needs=slicing)]
sample += [label((X + 4, Y + 68, 356, 40), MODE, "Text", 24, MUTED, text="Pads play the sample", needs=keys),
           label((X + 4, Y + 100, 356, 40), MODE, "Text", 24, MUTED, text="at different pitches.", needs=keys),
           panel((X + 392, Y, 824, 184), needs=keys),
           label((X + 392, Y + 40, 824, 50), MODE, "Text", 34, TEXT, "horizontallyCentred", "Play it like a keyboard", True, keys),
           label((X + 392, Y + 94, 824, 40), MODE, "Text", 26, MUTED, "horizontallyCentred", "C3 is the original pitch. Tap SLICE to chop it across the pads.", needs=keys)]
for i in range(16):
    need = [] if i < 4 else [f"RangedEnabling/1/2/3/{P(SLICES)}"] if i < 8 else [f"IndexedEnabling/2/3/{P(SLICES)}"]
    sample.append(tap((X + 392 + i % 8 * 104, Y + i // 8 * 96, 96, 88), PAD, f"pad{i + 1}", str(i + 1), step=i + 1, steps=17, needs=slicing + need, size=32))
for i, (p, n, bi) in enumerate(((TRANSPOSE, "Transpose", True), (START_FINE, "Start Fine", True), (END_FINE, "End Fine", True), (VOLUME, "Volume", False))):
    sample += fader(X + i * 306, 548, 298, p, n, bi)

# ----- YOUTUBE page --------------------------------------------------------------------------------------------
LW = 736
youtube = [
    tap((X, 10, 220, 64), LINK, "link", "TURN ON", on=BUTTON, on_caption="TURN OFF"),
    label((X + 240, 10, 496, 64), STATUS, size=36, bold=True),
    panel((X, 86, LW, 456)),
]
steps = ("1.  Tap TURN ON above. A 6-digit code appears.", "2.  On your computer, open Ripper YouTube.", "3.  Click Ripper Link, enter the code, and connect.",
         "4.  Search on YouTube. The videos appear here.")
youtube.append(label((X + 28, 110, 680, 50), LINK, "Text", 32, TEXT, text="Connect YouTube", bold=True))
youtube += [label((X + 28, 176 + i * 52, 690, 44), LINK, "Text", 26, MUTED, text=t) for i, t in enumerate(steps)]
row = plate("row.png", LW, 72, BUTTON); lit = picture("row_on.png", LW, 72, lambda d, w, h: d.rounded_rectangle((0, 0, w - 1, h - 1), 10 * S, outline=RED, width=5 * S))
clear = picture("row_off.png", LW, 72, lambda d, w, h: None)
for i in range(6):
    y, need = 86 + i * 77, [f"FilterEmptyStrings/{P(TITLE + i)}"]
    youtube += [image((X, y, LW, 72), file=row, needs=need), label((X + 24, y, LW - 48, 72), TITLE + i, size=28, needs=need),
                button((X, y, LW, 72), ROW, lit, clear, i + 1, 7, need)]
youtube += [tap((X, 556, 364, 60), LIST_UP, "up", "PREVIOUS", "up", size=26), tap((X + 372, 556, 364, 60), LIST_DOWN, "down", "MORE", "down", size=26)]
RX, RW = 792, 456
youtube += [
    panel((RX, 10, RW, 292)),
    label((RX + 20, 16, RW - 40, 32), PLAY, "Text", 22, MUTED, text="NOW PLAYING"),
    label((RX + 20, 48, RW - 40, 48), NOW, size=28, bold=True),
    label((RX + 20, 98, RW - 40, 36), POSITION, size=26, colour=MUTED),
    image((RX + 12, 138, RW - 24, 48), file=picture("seek.png", RW - 24, 48, lambda d, w, h: d.rounded_rectangle((8 * S, h / 2 - 3 * S, w - 8 * S, h / 2 + 3 * S), 3 * S, fill=LINE))),
    slider((RX + 12, 138, RW - 24, 48), POSITION, thumb, picture("seek_glow.png", RW - 24, 48, lambda d, w, h: d.rounded_rectangle((8 * S, h / 2 - 3 * S, w - 8 * S, h / 2 + 3 * S), 3 * S, fill=RED))),
    tap((RX + 20, 202, RW - 40, 84), PLAY, "play", "PLAY", "play", size=32, on=BUTTON, on_caption="PAUSE", on_icon="pause"),
    button((RX, 316, RW, 226), GRAB, plate("grab_on.png", RW, 226, RED, "STOP AND KEEP", size=40, icon="stop"),
           plate("grab_off.png", RW, 226, "#3a1722", "GRAB", size=56, icon="dot", colour="#ff6d8e", border=RED)),
    label((RX, 556, RW, 60), SAMPLE, size=24, colour=MUTED, align="horizontallyCentred"),
]

tabs = [tab("SAMPLE", 0, sample), tab("YOUTUBE", 1, youtube)]
tui = {"pageData": {"version": 1, "componentDefinitions": {"version": 2, "importFiles": [], "localComponentDefinitions": definitions},
       "replacementStrings": [{"key": P(MODE), "value": ["Keys", "Slice"]}, {"key": P(SLICES), "value": ["4", "8", "16"]},
                              *({"key": P(p), "value": [str(i) for i in range(n)]} for p, n in ((PAD, 17), (ROW, 7), (CLEAR, 4)))],
       "info": {"version": 1, "type": "CompleteDescription"}, "tabs": tabs}}
(OUT / "TUI.json").write_text(json.dumps(tui, indent=1))

def qlinks(rows):   # rows of four, top row first
    flat = {f"Q-Link {n}": -1 for n in range(1, 17)}
    for r, four in enumerate(rows):
        for c, p in enumerate(four): flat[f"Q-Link {13 + c - 4 * r}"] = p
    return flat
main = [(SAMPLE, START, END, VOLUME), (TRANSPOSE, START_FINE, END_FINE, SLICES)]
(OUT / "Q-Links.json").write_text(json.dumps({"version": 4, "info": {"version": 1, "type": "CompleteDescription"},
    "Screen Mode Q-Links": {"version": 4, "map": [{"Tab": t + 1, "SubTab": 1, "Bank Direction": "RowTopDown", "Q-Links": qlinks(r)}
                                                   for t, r in enumerate((main, [(VIDEO, POSITION, -1, VOLUME)]))]},
    "Program Mode Q-Links": qlinks(main)}, indent=1))
