#!/usr/bin/env python3
"""Writes resources/templates/templates.json and resources/templates.qrc.

Every design of File > New from Template is described here with a few helpers. After changing one:
    python3 tools/templates/make_templates.py
    PEP_TEMPLATE_PREVIEWS=resources/templates/previews layerops     (draws the small pictures again)
"""
import json
import os

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "resources")
T = []


def rect(x, y, w, h, f=None, **o):
    return dict(k="rect", b=[x, y, w, h], **({"f": f} if f else {}), **o)


def ell(x, y, w, h, f=None, **o):
    return dict(k="ellipse", b=[x, y, w, h], **({"f": f} if f else {}), **o)


def circle(cx, cy, r, f=None, **o):
    return ell(cx - r, cy - r, 2 * r, 2 * r, f, **o)


def poly(x, y, w, h, f, sides, star=100, **o):
    return dict(k="poly", b=[x, y, w, h], f=f, sides=sides, star=star, **o)


def path(d, f, **o):
    return dict(k="path", d=d, f=f, **o)


def line(x1, y1, x2, y2, f, w=4, **o):
    return dict(k="line", b=[x1, y1, x2, y2], f=f, w=w, **o)


def dots(x, y, w, h, f, step, size, **o):
    return dict(k="dots", b=[x, y, w, h], f=f, step=step, size=size, **o)


def rays(x, y, w, h, f, count, **o):
    return dict(k="rays", b=[x, y, w, h], f=f, count=count, **o)


def custom(shape, x, y, w, h, f, **o):
    return dict(k="custom", shape=shape, b=[x, y, w, h], f=f, **o)


def photo(x, y, w, h, a, b, art="hills", **o):
    return dict(k="photo", b=[x, y, w, h], f=[a, b], art=art, **o)


def text(x, y, w, h, t, font, sz, c, al="l", st="Regular", **o):
    return dict(k="text", b=[x, y, w, h], t=t, font=font, sz=sz, c=c, al=al, st=st, **o)


def group(n, *items):
    return dict(k="group", n=n, items=list(items))


def add(id, name, cat, w, h, bg, about, *items, dpi=72, scale=1):
    T.append(dict(id=id, name=name, cat=cat, w=w, h=h, dpi=dpi, scale=scale, bg=bg, about=about, items=list(items)))


POP = "Poppins"

# ------------------------------------------------------------------ social posts
S = "Social Posts"
add("post-sale", "Big Sale", S, 1080, 1080, "#ff5a36", "A loud square post for a sale or special offer.",
    rays(0, 0, 1080, 1080, "#ff7048", 14, n="Rays"),
    circle(540, 540, 418, "#fff3df", n="Disc"),
    text(140, 218, 800, 60, "THIS WEEKEND ONLY", POP, 38, "#1f2a44", "c", "SemiBold", tr=160),
    text(140, 278, 800, 330, "BIG SALE", "Anton", 214, "#ff5a36", "c"),
    rect(300, 590, 480, 130, "#1f2a44", r=65, n="Offer"),
    text(300, 620, 480, 100, "UP TO 50% OFF", POP, 50, "#ffffff", "c", "Bold"),
    text(190, 768, 700, 60, "yourshop.com", POP, 36, "#1f2a44", "c"))

add("post-quote", "Quote", S, 1080, 1080, "#f3ece2", "A calm square post for a quote or a thought.",
    path("M 0 760 C 240 640 420 900 700 800 C 880 736 980 640 1080 660 L 1080 1080 L 0 1080 Z", "#dcc9b0", n="Wave"),
    path("M 0 890 C 300 800 520 1000 780 920 C 920 876 1010 820 1080 830 L 1080 1080 L 0 1080 Z", "#c57b57", n="Wave front"),
    text(100, 100, 300, 440, "“", "Abril Fatface", 320, "#c57b57"),
    text(110, 300, 860, 420, "Small steps every day add up to big results.", "DM Serif Display", 92, "#2f2a26", st="Italic", ld=108),
    text(110, 950, 700, 60, "YOUR NAME", POP, 32, "#fff7ec", st="SemiBold", tr=180))

add("post-photo", "Photo with Title", S, 1080, 1350, "#10232b", "A tall post: one photo with a headline over it.",
    photo(0, 0, 1080, 1350, "#f7b267", "#25505f", n="Your photo"),
    rect(70, 860, 940, 420, "#ffffff", r=28, n="Panel", shadow=[10, 40, 30]),
    text(120, 905, 840, 50, "TRAVEL DIARY", POP, 30, "#d9683c", st="SemiBold", tr=200),
    text(120, 955, 840, 200, "Seven days in the mountains", POP, 74, "#13262e", st="Bold", ld=84),
    text(120, 1180, 840, 60, "Swipe for the full story", POP, 34, "#5b6d74"))

add("post-launch", "New Arrival", S, 1080, 1350, "#e9e4ff", "Shows off one product with its name and price.",
    path("M 0 0 L 1080 0 L 1080 560 C 760 700 380 420 0 600 Z", ["#5b3df5", "#9a6bff", 0], n="Colour field"),
    text(80, 80, 700, 60, "NEW ARRIVAL", POP, 36, "#ffffff", st="SemiBold", tr=240),
    photo(190, 220, 700, 700, "#ffd9a0", "#ff7eb0", "leaves", r=60, n="Your product", shadow=[24, 60, 35]),
    text(80, 975, 920, 130, "Product name", POP, 92, "#241a55", "c", "Bold"),
    text(140, 1095, 800, 60, "One short line about why it is great", POP, 34, "#5a5288", "c"),
    rect(390, 1185, 300, 92, "#5b3df5", r=46, n="Price"),
    text(390, 1198, 300, 70, "$29", POP, 48, "#ffffff", "c", "Bold"))

add("story-event", "Event Story", S, 1080, 1920, "#170f3a", "A full-screen story that announces an event.",
    rect(0, 0, 1080, 1920, ["#ff4f7b", "#3a1c8f", 90], n="Background colour"),
    circle(920, 260, 330, "#ffffff", o=10, n="Circle"),
    circle(90, 1640, 420, "#ffffff", o=8, n="Circle 2"),
    text(90, 220, 900, 60, "SAVE THE DATE", POP, 42, "#ffe1ea", st="SemiBold", tr=260),
    text(90, 285, 900, 480, "OPEN\nHOUSE", "Anton", 230, "#ffffff", ld=236),
    photo(90, 830, 900, 620, "#ffcf8a", "#d6456b", "lights", r=44, n="Your photo"),
    text(90, 1500, 900, 90, "Saturday, June 14", POP, 64, "#ffffff", st="Bold"),
    text(90, 1590, 900, 120, "2 PM to 6 PM\n12 Main Street", POP, 42, "#ffe1ea", ld=58))

add("story-tips", "Three Tips Story", S, 1080, 1920, "#fff4d6", "A story with a short numbered list.",
    circle(1000, 60, 420, "#ffc93c", n="Sun"),
    text(90, 240, 900, 420, "3 tips for\nbetter photos", POP, 118, "#1c3144", st="Black", ld=132),
    group("Tip 1", rect(90, 720, 900, 300, "#ffffff", r=36, n="Card", shadow=[6, 30, 14]), circle(210, 870, 66, "#ff6b4a", n="Number back"),
          text(144, 818, 132, 110, "1", POP, 72, "#ffffff", "c", "Bold"),
          text(320, 802, 620, 190, "Find the light\nTurn towards a window.", POP, 46, "#1c3144", st="SemiBold", ld=70)),
    group("Tip 2", rect(90, 1060, 900, 300, "#ffffff", r=36, n="Card", shadow=[6, 30, 14]), circle(210, 1210, 66, "#2bb3a3", n="Number back"),
          text(144, 1158, 132, 110, "2", POP, 72, "#ffffff", "c", "Bold"),
          text(320, 1142, 620, 190, "Get closer\nFill the picture.", POP, 46, "#1c3144", st="SemiBold", ld=70)),
    group("Tip 3", rect(90, 1400, 900, 300, "#ffffff", r=36, n="Card", shadow=[6, 30, 14]), circle(210, 1550, 66, "#5673e8", n="Number back"),
          text(144, 1498, 132, 110, "3", POP, 72, "#ffffff", "c", "Bold"),
          text(320, 1482, 620, 190, "Keep it simple\nOne subject is enough.", POP, 46, "#1c3144", st="SemiBold", ld=70)))

add("link-article", "Article Link Image", S, 1200, 630, "#0f3d3e", "The wide picture shown when a link is shared.",
    photo(680, 0, 520, 630, "#f2d492", "#2c7a6b", "leaves", n="Your photo"),
    path("M 0 0 L 720 0 L 620 630 L 0 630 Z", "#0f3d3e", n="Panel"),
    rect(70, 90, 90, 10, "#f2b134", n="Accent"),
    text(70, 125, 560, 330, "Ten plants that are hard to kill", "DM Serif Display", 82, "#fdf6e3", ld=92),
    text(70, 520, 500, 50, "YOURBLOG.COM", POP, 26, "#f2b134", st="SemiBold", tr=160))

# ------------------------------------------------------------------ thumbnails
H = "Video Thumbnails"
add("thumb-vlog", "Big Words", H, 1280, 720, "#ffd400", "Huge words beside a person, easy to read when small.",
    dots(700, 0, 580, 720, "#f5bd00", 34, 14, n="Dots"),
    photo(700, 60, 520, 600, "#ffb199", "#ff5e62", "person", r=36, n="Your photo", shadow=[10, 30, 35]),
    text(50, 60, 660, 190, "I TRIED", "Anton", 150, "#111111"),
    rect(40, 262, 640, 200, "#e4002b", n="Red box", rot=-2),
    text(60, 256, 640, 220, "30 DAYS", "Anton", 158, "#ffffff", rot=-2),
    text(50, 480, 660, 190, "OF THIS", "Anton", 150, "#111111"))

add("thumb-tutorial", "How To", H, 1280, 720, "#0b1f3a", "A clean title card for a lesson.",
    rect(0, 0, 1280, 720, ["#0b1f3a", "#14507a", 0], n="Background colour"),
    circle(1010, 360, 250, "#19c2b2", n="Circle"),
    photo(810, 160, 400, 400, "#bff4ea", "#157f86", "hills", round=1, n="Your photo"),
    rect(70, 110, 210, 66, "#19c2b2", r=33, n="Tag"),
    text(70, 121, 210, 56, "HOW TO", POP, 34, "#06232c", "c", "Bold"),
    text(70, 205, 680, 360, "Edit photos\nlike a pro", POP, 104, "#ffffff", st="Black", ld=120),
    text(70, 505, 660, 70, "Step by step, for beginners", POP, 38, "#a9d6e5"))

add("thumb-gaming", "Game Night", H, 1280, 720, "#12002b", "Neon colours for game videos and streams.",
    rect(0, 0, 1280, 720, ["#3b0a78", "#0a0118", 90], n="Background colour"),
    path("M 0 720 L 0 470 L 420 0 L 640 0 Z", "#ff2bd6", o=85, n="Slash"),
    path("M 120 720 L 660 0 L 720 0 L 230 720 Z", "#26e7ff", o=90, n="Slash 2"),
    photo(720, 70, 500, 580, "#26e7ff", "#5a10c9", "person", r=20, n="Your photo"),
    rect(720, 70, 500, 580, None, r=20, s=["#26e7ff", 8], n="Neon edge"),
    text(48, 236, 700, 200, "FINAL BOSS", "Righteous", 104, "#ffffff", shadow=[8, 6, 80]),
    text(52, 366, 640, 110, "NO DAMAGE RUN", "Bebas Neue", 78, "#ffe600", tr=40, shadow=[5, 4, 80]))

add("thumb-versus", "This or That", H, 1280, 720, "#ffffff", "Two pictures compared side by side.",
    photo(0, 0, 640, 720, "#ffcf70", "#f0592a", "hills", n="Left photo"),
    photo(640, 0, 640, 720, "#8fd3f4", "#2a4d9b", "hills", n="Right photo"),
    rect(632, 0, 16, 720, "#ffffff", n="Divider"),
    circle(640, 330, 118, "#ffffff", n="Badge edge"),
    circle(640, 330, 102, "#111111", n="Badge"),
    text(540, 262, 200, 140, "VS", "Anton", 104, "#ffffff", "c"),
    rect(0, 560, 632, 160, "#111111", o=78, n="Left strip"),
    rect(648, 560, 632, 160, "#111111", o=78, n="Right strip"),
    text(20, 592, 592, 110, "OPTION A", "Anton", 78, "#ffffff", "c"),
    text(668, 592, 592, 110, "OPTION B", "Anton", 78, "#ffffff", "c"))

# ------------------------------------------------------------------ posters (18 x 24 in)
P = "Posters & Flyers"
add("poster-music", "Live Music", P, 1800, 2400, "#0d0b21", "A concert poster with a glowing sunset.",
    rect(0, 0, 1800, 2400, ["#ff7a59", "#1a1147", 90], n="Background colour"),
    circle(900, 1010, 560, ["#ffe27a", "#ff3d81", 90], n="Sun"),
    group("Stripes across the sun", *[rect(900 - w, y, 2 * w, 14 + i * 9, "#7a2a63", n="Stripe") for i in range(5)
                                      for y in [1130 + i * 92] for w in [(560 ** 2 - (y - 1010) ** 2) ** .5 + 2]]),
    path("M 0 1700 L 300 1380 L 520 1590 L 860 1260 L 1180 1600 L 1420 1400 L 1800 1720 L 1800 2400 L 0 2400 Z", "#140d38", n="Mountains"),
    text(100, 150, 1600, 100, "SATURDAY NIGHT ON THE HILL", POP, 60, "#fff1d6", "c", "SemiBold", tr=200),
    text(60, 1670, 1680, 540, "LIVE MUSIC", "Bebas Neue", 360, "#fff1d6", "c", tr=10),
    line(500, 2100, 1300, 2100, "#ff7a59", 8, n="Line"),
    text(100, 2128, 1600, 100, "JULY 19 · DOORS OPEN AT 7 PM", POP, 58, "#ffffff", "c", "Bold", tr=80),
    text(100, 2228, 1600, 80, "Band One  ·  Band Two  ·  Band Three", POP, 46, "#ffb199", "c"),
    dpi=150, scale=1.5)

add("poster-exhibition", "Exhibition", P, 1800, 2400, "#f4efe6", "Big simple shapes and fine type for a show or gallery.",
    circle(1160, 820, 520, "#e4572e", n="Circle"),
    rect(180, 620, 620, 1000, "#17377a", n="Rectangle"),
    path("M 800 1620 L 1680 1620 L 1240 860 Z", "#f3b61f", n="Triangle"),
    circle(490, 420, 150, "#1b1b1b", n="Dot"),
    text(180, 1700, 1440, 420, "Shape & Color", "Abril Fatface", 210, "#1b1b1b", ld=220),
    line(180, 2130, 1620, 2130, "#1b1b1b", 6, n="Line"),
    text(180, 2160, 900, 140, "Modern art exhibition\nCity Gallery, Hall 2", POP, 46, "#1b1b1b", ld=64),
    text(1000, 2160, 620, 140, "March 3 to May 28\nFree entry", POP, 46, "#1b1b1b", "r", ld=64),
    dpi=150, scale=1.5)

add("poster-movie", "Movie Night", P, 1800, 2400, "#142850", "A retro poster for an outdoor cinema.",
    rays(-600, -240, 3000, 2400, "#1c3769", 18, n="Rays"),
    circle(900, 960, 470, "#f9d56e", n="Moon"),
    group("Film strip", rect(-60, 1180, 1920, 420, "#0c1a33", n="Strip", rot=-6),
          dots(-40, 1212, 1880, 40, "#f4efe1", 92, 34, n="Holes top", rot=-6),
          dots(-40, 1530, 1880, 40, "#f4efe1", 92, 34, n="Holes bottom", rot=-6)),
    text(90, 1255, 1620, 280, "MOVIE NIGHT", "Righteous", 224, "#ff6f59", "c", rot=-6),
    text(150, 200, 1500, 140, "Under the stars", "Lobster Two", 104, "#f4efe1", "c", "Bold"),
    text(150, 1750, 1500, 250, "FRIDAY AT SUNSET", "Bebas Neue", 170, "#f9d56e", "c", tr=40),
    text(150, 1980, 1500, 190, "Bring a blanket. We bring the popcorn.\nRiverside Park, free for everyone", POP, 52, "#f4efe1", "c", ld=76),
    dpi=150, scale=1.5)

add("poster-motivation", "Photo Poster", P, 1800, 2400, "#ffffff", "One large photo with a word underneath, ready to frame.",
    photo(120, 120, 1560, 1700, "#f6d6bd", "#4e7e8a", n="Your photo"),
    text(120, 1850, 1560, 380, "WANDER", "Bebas Neue", 250, "#222222", "c", tr=280),
    text(120, 2200, 1560, 90, "not all who travel are lost", "DM Serif Display", 62, "#7a7a7a", "c", "Italic"),
    dpi=150, scale=1.5)

add("flyer-sale", "Yard Sale Flyer", P, 1100, 1700, "#fdf0d5", "A half-page flyer (5.5 × 8.5 inches).",
    path("M 0 0 L 1100 0 L 1100 620 L 550 760 L 0 620 Z", "#c1121f", n="Top"),
    dots(40, 40, 1040, 120, "#d6404b", 40, 12, n="Dots"),
    text(60, 180, 980, 300, "YARD SALE", "Anton", 228, "#fdf0d5", "c"),
    text(60, 500, 980, 90, "Everything must go!", "Permanent Marker", 68, "#ffd166", "c"),
    text(100, 800, 900, 110, "SATURDAY, MAY 9", "Anton", 92, "#003049", "c"),
    text(100, 920, 900, 80, "8 AM to 2 PM", POP, 58, "#003049", "c", "SemiBold"),
    line(250, 1030, 850, 1030, "#c1121f", 6, n="Line"),
    text(140, 1060, 820, 330, "Furniture  ·  Toys  ·  Books\nTools  ·  Clothes  ·  Kitchen", POP, 48, "#003049", "c", ld=78),
    rect(100, 1300, 900, 260, "#003049", r=26, n="Address box"),
    text(100, 1345, 900, 190, "123 Oak Street\nLook for the balloons", POP, 60, "#fdf0d5", "c", "Bold", ld=86),
    dpi=300, scale=1.5)

add("flyer-cafe", "Café Opening Flyer", P, 1100, 1700, "#3d2b1f", "Announces a new place, with a photo.",
    photo(0, 0, 1100, 900, "#f0c38e", "#7b4b2a", "lights", n="Your photo"),
    path("M 0 860 C 280 760 820 760 1100 860 L 1100 1700 L 0 1700 Z", "#3d2b1f", n="Panel"),
    text(100, 890, 900, 80, "Grand Opening", "Pacifico", 62, "#f0c38e", "c"),
    text(60, 1010, 980, 260, "The Corner Café", "Abril Fatface", 128, "#fff7ec", "c", ld=126),
    text(130, 1235, 840, 140, "Fresh coffee, warm bread and\ncakes baked every morning", POP, 42, "#ead7c3", "c", ld=62),
    rect(230, 1440, 640, 100, "#f0c38e", r=50, n="Date back"),
    text(230, 1461, 640, 80, "Monday, September 1", POP, 44, "#3d2b1f", "c", "Bold"),
    text(130, 1575, 840, 60, "45 Station Road", POP, 36, "#ead7c3", "c"),
    dpi=300, scale=1.5)

# ------------------------------------------------------------------ cards
C = "Cards & Invitations"
add("card-clean", "Business Card, Light", C, 1050, 600, "#ffffff", "A clean business card (3.5 × 2 inches).",
    path("M 0 0 L 330 0 L 230 600 L 0 600 Z", ["#0fa3b1", "#0b5563", 90], n="Colour field"),
    circle(140, 300, 84, "#ffffff", n="Logo back"),
    text(56, 252, 168, 110, "YN", POP, 68, "#0b5563", "c", "Black"),
    text(380, 130, 640, 90, "Your Name", POP, 66, "#12262b", st="Bold"),
    text(380, 216, 640, 50, "YOUR JOB TITLE", POP, 26, "#0fa3b1", st="SemiBold", tr=160),
    rect(383, 290, 70, 6, "#0fa3b1", n="Line"),
    text(380, 330, 640, 180, "555 010 1234\nyou@example.com\nexample.com", POP, 30, "#40565c", ld=48),
    dpi=300)

add("card-dark", "Business Card, Dark", C, 1050, 600, "#16181d", "A dark, elegant business card with gold lines.",
    rect(36, 36, 978, 528, None, s=["#c9a24b", 3], n="Gold frame"),
    poly(465, 96, 120, 120, "#c9a24b", 4, n="Mark"),
    text(465, 118, 120, 90, "Y", "Abril Fatface", 60, "#16181d", "c"),
    text(100, 236, 850, 110, "Your Name", "Abril Fatface", 80, "#f3ead3", "c"),
    text(100, 345, 850, 50, "PHOTOGRAPHER", POP, 26, "#c9a24b", "c", "SemiBold", tr=320),
    text(100, 440, 850, 50, "example.com   ·   555 010 1234", POP, 28, "#d9d4c7", "c"),
    dpi=300)

add("invite-birthday", "Birthday Invitation", C, 1000, 1400, "#fff0f3", "A cheerful 5 × 7 inch invitation.",
    group("Balloons",
          line(170, 330, 200, 640, "#8a8fa3", 4, n="String"), ell(70, 90, 200, 245, "#ff5d8f", n="Balloon"), ell(112, 130, 38, 62, "#ffffff", o=55, n="Shine", rot=20),
          line(840, 300, 815, 560, "#8a8fa3", 4, n="String"), ell(740, 60, 200, 245, "#38b6ff", n="Balloon"), ell(782, 100, 38, 62, "#ffffff", o=55, n="Shine", rot=20),
          line(905, 520, 880, 690, "#8a8fa3", 4, n="String"), ell(820, 300, 170, 210, "#ffc42e", n="Balloon"), ell(855, 335, 32, 52, "#ffffff", o=55, n="Shine", rot=20)),
    text(100, 390, 800, 80, "You're invited to", POP, 46, "#4a3a5a", "c"),
    text(40, 450, 920, 230, "Emma's", "Pacifico", 150, "#ff5d8f", "c"),
    text(60, 700, 880, 150, "7th BIRTHDAY", POP, 98, "#4a3a5a", "c", "Black"),
    text(100, 880, 800, 200, "Sunday, April 12 at 3 PM\n24 Maple Lane", POP, 44, "#4a3a5a", "c", ld=70),
    path("M 0 1160 C 180 1080 330 1230 520 1160 C 710 1090 850 1230 1000 1150 L 1000 1400 L 0 1400 Z", "#38b6ff", n="Wave"),
    text(100, 1245, 800, 70, "RSVP  555 010 1234", POP, 40, "#ffffff", "c", "Bold"),
    dpi=300, scale=1.5)

add("invite-wedding", "Wedding Invitation", C, 1000, 1400, "#fbf8f1", "Fine script and a leaf frame, 5 × 7 inches.",
    rect(50, 50, 900, 1300, None, s=["#8ea387", 3], n="Outer frame"),
    rect(68, 68, 864, 1264, None, s=["#8ea387", 1.5], n="Inner frame"),
    group("Leaves", *[path(f"M 500 {y0} Q {500 + s * 70} {y0 - 62} {500 + s * 170} {y0 - 40} Q {500 + s * 90} {y0 + 16} 500 {y0} Z", c, n="Leaf")
                      for y0, c in ((250, "#8ea387"), (285, "#b3c2a8")) for s in (-1, 1)],
          circle(500, 262, 13, "#c9a24b", n="Berry"), circle(476, 240, 9, "#c9a24b", n="Berry"), circle(524, 240, 9, "#c9a24b", n="Berry")),
    text(120, 340, 760, 60, "TOGETHER WITH THEIR FAMILIES", POP, 26, "#6e7c68", "c", tr=180),
    text(60, 410, 880, 260, "Olivia", "Great Vibes", 160, "#3f4a3b", "c"),
    text(60, 600, 880, 110, "&", "DM Serif Display", 80, "#c9a24b", "c", "Italic"),
    text(60, 675, 880, 260, "James", "Great Vibes", 160, "#3f4a3b", "c"),
    text(120, 920, 760, 70, "invite you to celebrate their wedding", "DM Serif Display", 38, "#3f4a3b", "c", "Italic"),
    line(420, 1005, 580, 1005, "#c9a24b", 3, n="Line"),
    text(120, 1035, 760, 60, "SATURDAY, SEPTEMBER 20", POP, 34, "#3f4a3b", "c", "SemiBold", tr=120),
    text(120, 1095, 760, 130, "at four in the afternoon\nRose Garden Estate", POP, 32, "#6e7c68", "c", ld=52),
    dpi=300, scale=1.5)

add("card-thanks", "Thank You Card", C, 1400, 1000, "#ffe9dc", "A wide 7 × 5 inch card.",
    group("Flowers", *[item for cx, cy, r, c, m in ((140, 860, 120, "#f28482", "#ffd97d"), (330, 930, 90, "#84a59d", "#fff3e6"),
                                                 (1270, 130, 130, "#f6bd60", "#8d5a3b"), (1090, 60, 90, "#f28482", "#ffd97d"),
                                                 (1330, 340, 70, "#84a59d", "#fff3e6"))
                       for item in (poly(cx - r, cy - r, 2 * r, 2 * r, c, 9, 62, n="Petals"), circle(cx, cy, r * .3, m, n="Middle"))]),
    text(100, 250, 1200, 460, "Thank you", "Great Vibes", 270, "#5f4b41", "c"),
    text(250, 660, 900, 130, "for the lovely gift and for\nspending the day with us", POP, 42, "#7d675b", "c", ld=62),
    dpi=300, scale=1.5)

add("card-holiday", "Holiday Photo Card", C, 1400, 1000, "#0f4c3a", "Your family photo with a winter greeting, 7 × 5 inches.",
    photo(60, 60, 820, 880, "#ffe3b3", "#4d8f8b", "lights", n="Your photo", shadow=[8, 24, 45]),
    group("Snow", *[circle(925 + (i * 0.618034 % 1) * 440, 60 + (i * 0.754878 % 1) * 450, 4 + (i * 7) % 7, "#ffffff", o=55, n="Flake") for i in range(22)]),
    group("Tree", poly(1060, 90, 160, 160, "#e63946", 5, 45, n="Star"),
          path("M 1140 180 L 1240 330 L 1040 330 Z", "#58b368", n="Tree top"), path("M 1140 270 L 1270 440 L 1010 440 Z", "#46a05a", n="Tree middle"),
          rect(1120, 440, 40, 50, "#8d5a3b", n="Trunk")),
    text(900, 530, 480, 260, "Happy\nHolidays", "Lobster Two", 118, "#fff3e6", "c", "Bold", ld=122),
    text(900, 800, 480, 120, "with love from\nthe Miller family", POP, 34, "#cfe8dc", "c", ld=50),
    dpi=300, scale=1.5)

add("certificate", "Certificate", C, 1650, 1275, "#fffdf6", "An award to print on a Letter page.",
    rect(45, 45, 1560, 1185, None, s=["#1d3557", 16], n="Outer frame"),
    rect(78, 78, 1494, 1119, None, s=["#c9a24b", 4], n="Inner frame"),
    text(200, 170, 1250, 170, "CERTIFICATE", "Abril Fatface", 132, "#1d3557", "c", tr=60),
    text(200, 330, 1250, 70, "OF ACHIEVEMENT", POP, 40, "#c9a24b", "c", "SemiBold", tr=320),
    text(200, 440, 1250, 60, "This is proudly presented to", POP, 36, "#4c5b70", "c"),
    text(200, 490, 1250, 240, "Recipient Name", "Great Vibes", 144, "#1d3557", "c"),
    line(425, 690, 1225, 690, "#c9a24b", 3, n="Name line"),
    text(300, 720, 1050, 130, "for outstanding work and dedication\nto the art of photography", POP, 36, "#4c5b70", "c", ld=54),
    group("Seal", path("M 775 1010 L 745 1160 L 800 1125 L 825 1010 Z", "#a8432f", n="Ribbon"), path("M 875 1010 L 905 1160 L 850 1125 L 825 1010 Z", "#c1553d", n="Ribbon"),
          poly(735, 885, 180, 180, "#c9a24b", 24, 88, n="Seal edge"), circle(825, 975, 62, "#e3c67b", n="Seal"), poly(785, 933, 80, 80, "#fffdf6", 5, 42, n="Star")),
    line(240, 1080, 600, 1080, "#1d3557", 3, n="Date line"), text(240, 1090, 360, 50, "Date", POP, 28, "#4c5b70", "c"),
    line(1050, 1080, 1410, 1080, "#1d3557", 3, n="Signature line"), text(1050, 1090, 360, 50, "Signature", POP, 28, "#4c5b70", "c"),
    dpi=300, scale=2)

# ------------------------------------------------------------------ photo layouts
L = "Photo Layouts"
add("layout-grid", "Four Photo Grid", L, 1200, 1200, "#ffffff", "Four photos with even white gaps (8 × 8 inches).",
    photo(40, 40, 550, 740, "#ffd3a5", "#e2725b", "hills", n="Photo 1"),
    photo(610, 40, 550, 355, "#a1c4fd", "#3f6fb5", "hills", n="Photo 2"),
    photo(610, 415, 550, 365, "#c6e6b4", "#3f8f6b", "leaves", n="Photo 3"),
    photo(40, 800, 1120, 360, "#e0c3fc", "#7a5cc0", "lights", n="Photo 4"),
    dpi=300, scale=2)

add("layout-instant", "Instant Photos", L, 1600, 1200, "#cdb79e", "Three little prints on a table.",
    rect(0, 0, 1600, 1200, ["#d9c4aa", "#b79b7c", 60], n="Table"),
    *[group(f"Print {i + 1}", rect(x, y, 440, 530, "#fdfdfa", n="Paper", shadow=[8, 22, 40]),
            photo(x + 30, y + 30, 380, 380, a, b, art, n=f"Photo {i + 1}"),
            text(x + 20, y + 428, 400, 80, t, "Permanent Marker", 42, "#3b3b3b", "c"))
      for i, (x, y, a, b, art, t) in enumerate(((90, 130, "#ffd3a5", "#e2725b", "hills", "the beach"),
                                                (580, 330, "#a1c4fd", "#3f6fb5", "person", "old friends"),
                                                (1070, 160, "#c6e6b4", "#3f8f6b", "leaves", "garden party")))],
    text(100, 930, 1400, 200, "Summer memories", "Pacifico", 110, "#5a4330", "c"),
    dpi=200, scale=1.5)

add("layout-collage", "Story in Three Photos", L, 1100, 1400, "#f7f7f5", "One wide photo, two small ones and a caption (11 × 14 inches).",
    photo(60, 60, 980, 620, "#fbc2a4", "#3d6e8c", "hills", n="Photo 1"),
    photo(60, 700, 480, 480, "#ffe29a", "#d98841", "lights", n="Photo 2"),
    photo(560, 700, 480, 480, "#bfe3d0", "#2f7f79", "leaves", n="Photo 3"),
    text(60, 1215, 980, 90, "Our weekend away", "DM Serif Display", 66, "#262626", "c"),
    text(60, 1300, 980, 50, "OCTOBER 2026", POP, 24, "#8a8a8a", "c", "SemiBold", tr=300),
    dpi=200, scale=2)

add("banner-channel", "Channel Banner", "Banners", 2560, 1440, "#101820", "The words stay inside the part every screen shows.",
    rect(0, 0, 2560, 1440, ["#ff8a5c", "#5b2a86", 0], n="Background colour"),
    path("M 0 1000 C 500 820 900 1180 1400 980 C 1850 800 2200 980 2560 860 L 2560 1440 L 0 1440 Z", "#ffffff", o=14, n="Wave"),
    path("M 0 1130 C 520 980 1000 1300 1500 1110 C 1950 940 2250 1130 2560 1010 L 2560 1440 L 0 1440 Z", "#ffffff", o=14, n="Wave 2"),
    text(507, 545, 1546, 200, "YOUR CHANNEL", POP, 160, "#ffffff", "c", "Black"),
    text(507, 755, 1546, 90, "New videos every Tuesday", POP, 62, "#ffe9dc", "c", "SemiBold"))

add("banner-shop", "Website Banner", "Banners", 1920, 720, "#eaf4f4", "A wide header picture for a home page.",
    photo(1020, 0, 900, 720, "#cce3de", "#4f8a83", "leaves", n="Your photo"),
    path("M 0 0 L 1180 0 C 1060 240 1120 480 980 720 L 0 720 Z", "#eaf4f4", n="Panel"),
    text(120, 140, 850, 60, "SPRING COLLECTION", POP, 30, "#4f8a83", st="SemiBold", tr=220),
    text(120, 195, 880, 270, "Fresh looks for brighter days", "DM Serif Display", 104, "#20403d", ld=116),
    rect(120, 505, 280, 86, "#20403d", r=43, n="Button"),
    text(120, 523, 280, 60, "Shop now", POP, 34, "#ffffff", "c", "SemiBold"))

out = os.path.join(ROOT, "templates")
with open(os.path.join(out, "templates.json"), "w", encoding="utf-8") as f:
    f.write('{"templates": [\n' + ",\n".join(json.dumps(t, ensure_ascii=False, separators=(",", ":")) for t in T) + "\n]}\n")
files = ["templates.json"] + ["fonts/" + n for n in sorted(os.listdir(os.path.join(out, "fonts")))] + [f"previews/{t['id']}.jpg" for t in T]
with open(os.path.join(ROOT, "templates.qrc"), "w") as f:
    f.write('<RCC>\n    <qresource prefix="/templates">\n' + "".join(f'        <file alias="{n}">templates/{n}</file>\n' for n in files)
            + "    </qresource>\n</RCC>\n")
for t in T:  # an empty picture until the real one is drawn, so the program can be built
    p = os.path.join(out, "previews", t["id"] + ".jpg")
    if not os.path.exists(p):
        open(p, "wb").close()
print(len(T), "templates")
