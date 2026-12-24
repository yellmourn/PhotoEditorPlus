#!/usr/bin/env python3
"""Draws the icons that only the other workspace styles use (our own drawings, 24 x 24).

resources/looks/common/    in one color, light gray #d4d4d4 (Icons.cpp turns it into the style's color)
resources/looks/paintnet/  in colors, used instead of resources/icons/<name>.svg there
Run it, then make_qrc.py.
"""
import pathlib

OUT = pathlib.Path(__file__).resolve().parents[2] / "resources" / "looks"
G = "#d4d4d4"


def svg(body):
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">{body}</svg>\n'


def line(d, c=G, w=1.7, extra=""):
    return f'<path d="{d}" fill="none" stroke="{c}" stroke-width="{w}" stroke-linecap="round" stroke-linejoin="round" {extra}/>'


def fill(d, c=G, extra=""):
    return f'<path d="{d}" fill="{c}" {extra}/>'


def box(x, y, w, h, c=G, sw=1.7, f="none", r=0):
    return f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" fill="{f}" stroke="{c}" stroke-width="{sw}"/>'


def solid(x, y, w, h, c=G, r=0):
    return f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" fill="{c}"/>'


def dot(x, y, r, c=G):
    return f'<circle cx="{x}" cy="{y}" r="{r}" fill="{c}"/>'


def ring(x, y, r, c=G, w=1.7, f="none"):
    return f'<circle cx="{x}" cy="{y}" r="{r}" fill="{f}" stroke="{c}" stroke-width="{w}"/>'


def handles(c=G):
    return "".join(solid(x, y, 4, 4, c) for x in (3, 17) for y in (3, 17))


def checker(x0, y0, n, s, c=G):
    return "".join(solid(x0 + i * s, y0 + j * s, s, s, c) for i in range(n) for j in range(n) if (i + j) % 2 == 0)


star = lambda x, y, r, c=G: fill(f"M{x} {y-r}Q{x} {y} {x+r} {y}Q{x} {y} {x} {y+r}Q{x} {y} {x-r} {y}Q{x} {y} {x} {y-r}Z", c)

common = {
    "transform": box(5, 5, 14, 14) + handles() + dot(12, 12, 1.6),
    "warp": line("M4 6Q12 1 20 6M4 6Q9 12 4 18M20 6Q15 12 20 18M4 18Q12 23 20 18M12 3.6V20.4M6.4 12H17.6", w=1.5),
    "pin": fill("M14 3L21 10L18.5 11L15.5 14L15 18.5L10.7 14.2L4 20.6L3.4 20L9.8 13.3L5.5 9L10 8.5L13 5.5Z"),
    "select-color": box(3.5, 3.5, 13, 13, sw=1.6).replace('stroke-width="1.6"', 'stroke-width="1.6" stroke-dasharray="3 2.2"')
        + fill("M18.6 8.2L21 10.6L13.5 18L10.6 19.2L10 18.6L11.2 15.7Z"),
    "sparkle": star(10, 13, 8) + star(18.5, 5.5, 4),
    "expand": box(8, 8, 8, 8) + line("M3 8V3H8M16 3H21V8M21 16V21H16M8 21H3V16"),
    "wand-stars": line("M4 20L14 10", w=2.4) + star(17, 6.5, 4.5) + star(8, 5, 2.8) + star(19, 15, 2.8),
    "reset": line("M5 8.5A8 8 0 1 1 4.6 14.5M5 3.5V8.8H10.3", w=2),
    "undo-curve": line("M9 4L4 9L9 14M4.5 9H14A5.5 5.5 0 0 1 14 20H9", w=2.1),
    "redo-curve": line("M15 4L20 9L15 14M19.5 9H10A5.5 5.5 0 0 0 10 20H15", w=2.1),
    "flask": fill("M9 3H15V4.5H14V9.5L20 19.5Q20.5 21 19 21H5Q3.5 21 4 19.5L10 9.5V4.5H9Z") + dot(10, 17, 1.4, "#ffffff") + dot(14, 15, 1, "#ffffff"),
    "vector": ring(5.5, 5.5, 2.3) + ring(18.5, 5.5, 2.3) + ring(12, 19, 2.3) + line("M6.4 7.8Q8 13 11 16.8M17.6 7.8Q16 13 13 16.8M7.8 5.5H16.2", w=1.5),
    "pixel": ring(12, 12, 8.5).replace("/>", ' stroke-dasharray="3 2.4"/>') + line("M9 15L15.5 8.5", w=3),
    "layout": box(4, 4, 6, 16) + line("M14 5H20M14 10H20M14 15H20M14 20H20"),
    "ai": star(9, 12, 7) + star(18, 6, 4) + star(18, 18, 4),
    "dots-v": dot(12, 5, 2) + dot(12, 12, 2) + dot(12, 19, 2),
    "dots-h": dot(5, 12, 2) + dot(12, 12, 2) + dot(19, 12, 2),
    "grid": "".join(solid(x, y, 5, 5) for x in (3, 9.5, 16) for y in (3, 9.5, 16)),
    "page-a": ring(9, 9, 6) + box(10, 10, 11, 11, f="#202020", r=2) + line("M13 19L15.5 12.5L18 19M13.8 17H17.2", w=1.4),
    "bool-add": fill("M3 3H14V9A6 6 0 1 1 9 14H3Z") + dot(15, 15, 6.5),
    "bool-subtract": fill("M3 3H14V8.2A7 7 0 0 0 8.2 14H3Z") + ring(15, 15, 6, w=1.3),
    "bool-intersect": box(3.7, 3.7, 10.6, 10.6, sw=1.2) + ring(15, 15, 6, w=1.2) + fill("M9 14.3A6 6 0 0 1 14.3 9V14.3Z"),
    "bool-divide": fill("M3 3H13V7.6A7.6 7.6 0 0 0 7.6 13H3Z") + fill("M9 14.3A6 6 0 0 1 14.3 9V14.3Z") + fill("M15.8 9V15.8H9A6.2 6.2 0 1 0 15.8 9Z"),
    "bool-combine": fill("M3 3H14.3V9A6 6 0 0 0 9 14.3H3Z") + fill("M15.8 9V15.8H9A6.2 6.2 0 1 0 15.8 9Z"),
    "order": box(3.5, 3.5, 8, 8) + box(8, 8, 8, 8, f="#606060") + box(12.5, 12.5, 8, 8, f="#909090"),
    "mirror-h": fill("M10.5 4V20H2Z") + line("M13.5 4V20H22Z", w=1.5),
    "mirror-v": fill("M4 10.5H20L4 2Z") + line("M4 13.5H20L4 22Z", w=1.5),
    "align": line("M4 3V21", w=1.8) + solid(7, 6, 13, 4) + solid(7, 14, 8, 4),
    "insert-behind": box(4, 4, 10, 10) + ring(15, 15, 6, f="#606060"),
    "insert-inside": box(3.5, 3.5, 17, 17) + dot(12, 12, 4.5),
    "insert-top": box(4, 8, 11, 11) + dot(16, 8, 5),
    "snap": line("M5.5 9.5L11 4A7 7 0 0 1 20 13L14.5 18.5L11.3 15.3L16.6 10A2.6 2.6 0 0 0 13 6.4L8.7 11.7Z", w=1.6, extra='transform="rotate(4 12 12)"'),
    "wrap": line("M8 2V16H22M2 8H16V22", w=2.2) + line("M8 16L16 8", w=1.2),
    "eraser-on": fill("M13.5 4L21 11.5L12 20H7L3 16V14.5Z") + line("M4 21H20", w=1.6),
    "alpha": checker(3, 3, 3, 6),
    "reload": line("M19.5 9A8 8 0 0 0 5 8.5M4.5 15A8 8 0 0 0 19 15.5M5 3.5V8.5H10M19 20.5V15.5H14", w=2),
    "funnel": line("M3.5 4H20.5L14 12V20L10 17V12Z", w=1.7),
    "lines": line("M4 6H20M4 12H20M4 18H20", w=2),
    "plus": line("M12 3.5V20.5M3.5 12H20.5", w=2.2),
    "up": line("M3.5 16L12 8L20.5 16", w=2.2),
    "down": line("M3.5 8L12 16L20.5 8", w=2.2),
    "sliders": line("M3 6H21M3 12H21M3 18H21", w=1.8) + solid(13, 3.5, 3, 5) + solid(6, 9.5, 3, 5) + solid(15, 15.5, 3, 5),
    "bookmark": line("M6 3.5H18V20.5L12 15.5L6 20.5Z", w=2),
    "chooser": box(3, 4, 18, 16) + line("M3 8.5H21M9 8.5V20", w=1.7),
    "new-page": line("M6 3H14L19 8V21H6V3M14 3V8H19", w=1.7),
    "open": line("M3 19V5H9L11 7.5H19V10.5M3 19L6 10.5H22L19 19Z", w=1.7),
    "save": line("M4 4H17L20 7V20H4ZM8 4V9H15V4M7 20V13H17V20", w=1.7),
    "copy": box(8, 8, 12, 12) + line("M5 15.5H4V4H15.5V5", w=1.7),
    "anchor": ring(12, 5, 2.2) + line("M12 7.5V21M8 10H16M4 13.5Q5 20.5 12 21Q19 20.5 20 13.5", w=1.8),
    "merge": line("M12 3V12M8.5 9L12 12.5L15.5 9M4 16H20M4 20H20", w=1.8),
    "mask": box(3.5, 4.5, 17, 15) + dot(12, 12, 4),
    "new-group": line("M3 19V5H9L11 7.5H21V19ZM12 10.5V16M9.2 13.2H14.8", w=1.7),
    "new-layer": line("M6 3H14L19 8V21H6V3M12.5 11V17M9.5 14H15.5", w=1.7),
    "delete": box(3.5, 3.5, 17, 17, r=2) + line("M8.5 8.5L15.5 15.5M15.5 8.5L8.5 15.5", w=2.2),
    "fx": f'<text x="12" y="17.5" font-family="serif" font-size="16" font-style="italic" font-weight="bold" text-anchor="middle" fill="{G}">fx</text>',
    "fx-box": box(3, 4, 18, 16, r=2) + line("M10 8.5H7V16M7 12H9.5M12 8.5L17 16M17 8.5L12 16", w=1.6),
    "hourglass": fill("M5 3H19V5L13.5 12L19 19V21H5V19L10.5 12L5 5Z"),
    "half": ring(12, 12, 8) + fill("M12 4A8 8 0 0 1 12 20Z"),
    "edit": line("M20 12V20.5H3.5V4H12M9 15L10 11.5L18.5 3L21 5.5L12.5 14Z", w=1.7),
    "pattern": checker(3, 3, 5, 3.6),
    "bin": line("M4 6.5H20M9 6V3.5H15V6M6 6.5L7 21H17L18 6.5M10 10V17.5M14 10V17.5", w=1.6),
    "gear": f'<g fill="{G}">' + "".join(f'<rect x="10.4" y="2.5" width="3.2" height="5" rx="0.8" transform="rotate({a} 12 12)"/>' for a in range(0, 360, 45))
        + "</g>" + ring(12, 12, 4.8, w=3.2),
    "help": ring(12, 12, 9.2) + line("M9.2 9.5A2.9 2.9 0 1 1 12 12.6V14.2", w=1.9) + dot(12, 17.4, 1.3),
    "hammer": line("M4 20L12.5 11.5", w=3) + fill("M9 6L13 3Q17 3.5 20.5 8L17 11.5L15 9.5L13 11L9.5 7.5Z"),
    "clock": ring(12, 12, 8.8) + line("M12 7V12.3L15.8 14.5", w=1.8),
    "layers2": box(7, 7, 13, 13) + line("M4 17V4H17", w=1.7),
    "fit": line("M8 3H3V8M16 3H21V8M21 16V21H16M8 21H3V16", w=1.8) + box(8, 9, 8, 6),
    "zoom-out": ring(10.5, 10.5, 6.8) + line("M15.6 15.6L21 21", w=2.4) + line("M7.5 10.5H13.5"),
    "zoom-in": ring(10.5, 10.5, 6.8) + line("M15.6 15.6L21 21", w=2.4) + line("M7.5 10.5H13.5M10.5 7.5V13.5"),
    "first": line("M5 4V20", w=2.2) + fill("M20 4V20L8 12Z"),
    "prev": fill("M18 4V20L6 12Z"),
    "next": fill("M6 4V20L18 12Z"),
    "last": line("M19 4V20", w=2.2) + fill("M4 4V20L16 12Z"),
    "page-size": line("M9 3H16L20 7V17H9ZM3 7V21H16M6 18L3 21L0 18", w=1.5, extra='transform="translate(2 0)"'),
    "cursor-pos": line("M3 3V9M3 3H9M3 3L10 10", w=1.6) + box(10.5, 10.5, 10, 10, sw=1.5),
    "sel-shown": box(3.5, 3.5, 17, 17).replace("/>", ' stroke-dasharray="3 2.6"/>') + ring(12, 12, 4, w=1.5),
    "images": box(3, 3, 13, 11) + box(8, 9, 13, 11, f="#3c3c3c"),
    "tool-options": box(3, 5, 18, 12) + line("M8 21H16M12 17V21M7 5L9 2.5H15L17 5", w=1.6),
    "documents": fill("M3 5H15L21 8.5H9ZM3 10.5H15L21 14H9ZM3 16H15L21 19.5H9Z"),
    "fonts": f'<text x="8" y="13" font-family="sans-serif" font-size="12" text-anchor="middle" fill="{G}">a</text>'
             f'<text x="16" y="19" font-family="sans-serif" font-size="13" font-weight="bold" text-anchor="middle" fill="{G}">b</text>',
    "crossed": ring(12, 12, 8.5, w=1.8) + line("M6 6L18 18", w=1.8),
    "list-box": box(3.5, 4.5, 17, 15, sw=1.6) + line("M7 9H17M7 12H17M7 15H17", w=1.4),
}

B, D, O, R, V, S, N = "#3a86c8", "#2f5f8a", "#e09b35", "#d2564b", "#7a4fc0", "#c9dff2", "#5a5a5a"
W = "#ffffff"

paintnet = {
    "marquee": box(3.5, 4.5, 17, 15, B, 1.5, S).replace("/>", ' stroke-dasharray="2.4 1.6"/>'),
    "lasso": f'<ellipse cx="13" cy="9.5" rx="8" ry="6" fill="{S}" stroke="{B}" stroke-width="1.6"/>' + line("M6.5 13Q3 16 6 18T4 21.5", B),
    "lasso-polygon": f'<path d="M4 18L8 4L20 7L17 15L10 13Z" fill="{S}" stroke="{B}" stroke-width="1.6" stroke-linejoin="round"/>',
    "lasso-magnetic": line("M6 4V11A6 6 0 0 0 18 11V4", R, 4) + line("M6 4V6.5M18 4V6.5", N, 4, 'stroke-linecap="butt"'),
    "marquee-ellipse": ring(12, 12, 8.2, B, 1.5, S),
    "magic-wand": line("M4 20.5L14.5 10", N, 2.6) + star(17, 6, 5, O) + star(8, 5, 3, O) + star(20, 15, 2.6, O),
    "move": fill("M4 3L16 14H10.5L4 20Z", B) + line("M18 13V22M13.5 17.5H22.5M18 13L16.8 14.4M18 13L19.2 14.4M18 22L16.8 20.6M18 22L19.2 20.6", N, 1.3),
    "path-select": f'<path d="M4 3L16 14H10.5L4 20Z" fill="{W}" stroke="{B}" stroke-width="1.5"/>' + line("M18 13V22M13.5 17.5H22.5", N, 1.3),
    "direct-select": f'<path d="M6 3L18 14H12.5L6 20Z" fill="{W}" stroke="{B}" stroke-width="1.5"/>',
    "zoom": line("M15.6 15.6L21 21", N, 3) + ring(10.3, 10.3, 7, D, 1.7, S) + line("M7.3 10.3H13.3M10.3 7.3V13.3", D, 1.6),
    "hand": f'<path d="M7 12V6.5A1.4 1.4 0 0 1 9.8 6.5V11V4.5A1.4 1.4 0 0 1 12.6 4.5V11V5.5A1.4 1.4 0 0 1 15.4 5.5V12V7.8A1.3 1.3 0 0 1 18 7.8V15Q18 21 12.5 21Q9 21 7.5 18L4 13.2A1.5 1.5 0 0 1 6 11.6Z" fill="#eab464" stroke="#8a5a1c" stroke-width="1.2" stroke-linejoin="round"/>',
    "bucket": f'<path d="M12 4L20.5 12L12.5 20L5 12.5Z" fill="#d6dbe0" stroke="{N}" stroke-width="1.5" stroke-linejoin="round"/>' + line("M8 9V5A3 3 0 0 1 13 5", N, 1.4)
        + fill("M5 11Q1.5 15 2 19Q3 21 4.5 19Q4 15 7.5 13Z", B),
    "gradient": '<defs><linearGradient id="g" x1="0" y1="1" x2="1" y2="0"><stop offset="0" stop-color="#2f6fd0"/><stop offset="1" stop-color="#8b4fd0"/></linearGradient></defs>'
        + '<rect x="3.5" y="4.5" width="17" height="15" fill="url(#g)" stroke="#404060" stroke-width="1.2"/>',
    "brush": line("M20 3.5L12 12", "#8aa0b4", 3.4) + line("M13 11L10.5 13.5", N, 4) + fill("M11.5 13.5Q12.5 19 3 20.5Q5.5 18 5.8 15.5Q7.5 11.5 11.5 13.5Z", B),
    "eraser": f'<path d="M13.5 4L21 11.5L12 20.5H8L3 15.5Z" fill="{W}" stroke="{V}" stroke-width="1.5" stroke-linejoin="round"/>' + fill("M13.5 4L21 11.5L16.7 15.7L9 8.5Z", "#c79fe8"),
    "pencil": f'<path d="M17.5 3.5L20.5 6.5L8 19L3.5 20.5L5 16Z" fill="#f0b45a" stroke="#a06a20" stroke-width="1.2" stroke-linejoin="round"/>' + fill("M3.5 20.5L4.4 17.8L6.2 19.6Z", "#404040"),
    "eyedropper": line("M13 9L5.5 16.5L4 20L7.5 18.5L15 11", N, 1.6) + line("M11.5 7L17 12.5", D, 2.6) + fill("M14 8.5L17 4.5Q19.5 2.5 21.5 4.5Q23 7 20 9L16 11.5Z", B),
    "clone-stamp": solid(3.5, 16.5, 17, 4, O) + fill("M9 16.5Q11 12 9.2 9A3.6 3.6 0 1 1 14.8 9Q13 12 15 16.5Z", "#8a5a3c") + solid(3.5, 19.4, 17, 1.6, "#8a5a1c"),
    "color-replace": dot(8, 15.5, 5.5, B) + dot(15.5, 8.5, 6, R)
        + f'<text x="15.5" y="12" font-family="sans-serif" font-size="9.5" font-weight="bold" text-anchor="middle" fill="{W}">2</text>',
    "type": f'<text x="12" y="20" font-family="serif" font-size="22" font-weight="bold" text-anchor="middle" fill="{N}">T</text>',
    "shape-line": line("M4 20Q4 11 8 9T9 3", B, 1.7) + line("M14 5Q21 5 19 10T14 19H20", B, 1.7) + dot(4, 20, 1.6, D) + dot(9, 3.4, 1.6, D),
    "shape-rect": box(3, 4, 11, 10, D, 1.2, B) + ring(12.5, 15.5, 5, V, 1.2, "#a878d8") + f'<path d="M18 7L23 17H14.5Z" fill="#7db57d" stroke="#4a7a4a" stroke-width="1.1"/>',
    "shape-ellipse": ring(12, 12, 8, V, 1.4, "#a878d8"),
    "shape-triangle": '<path d="M12 4L21 20H3Z" fill="#7db57d" stroke="#4a7a4a" stroke-width="1.4"/>',
    "cmd-new": f'<path d="M5 3H14L19 8V21H5Z" fill="{W}" stroke="{N}" stroke-width="1.3" stroke-linejoin="round"/>' + line("M14 3V8H19", N, 1.3),
    "folder": f'<path d="M2.5 19V5H9L11 7.5H19V11" fill="#e8b25c" stroke="#a8742a" stroke-width="1.2" stroke-linejoin="round"/>'
        '<path d="M2.5 19.5L6 11H22L18.5 19.5Z" fill="#f7cf87" stroke="#a8742a" stroke-width="1.2" stroke-linejoin="round"/>',
    "cmd-save": f'<path d="M3.5 3.5H18L20.5 6V20.5H3.5Z" fill="{V}" stroke="#4a2f80" stroke-width="1.2"/>' + solid(7, 4, 9, 6, W) + solid(7, 13.5, 10, 7, "#e3d8f4") + solid(12.5, 5, 2.2, 4, V),
    "cmd-print": solid(6, 3, 12, 6, W) + box(6, 3, 12, 6, N, 1.2) + solid(3, 8.5, 18, 8, D, 1.5) + solid(6.5, 13.5, 11, 7, W) + box(6.5, 13.5, 11, 7, N, 1.2) + dot(18, 11, 1, "#9ee07a"),
    "cmd-cut": line("M7 3L15.5 16M17 3L8.5 16", N, 1.7) + ring(6.5, 18.5, 2.7, B, 1.8) + ring(17.5, 18.5, 2.7, B, 1.8),
    "duplicate": box(3.5, 3.5, 11, 13, N, 1.2, W) + box(9, 8, 11, 13, B, 1.3, S),
    "cmd-paste": solid(3.5, 4.5, 13, 16, "#d9a25a", 1) + solid(7, 2.8, 6, 4, N, 1) + f'<path d="M10 10H17L21 14V21.5H10Z" fill="{W}" stroke="{N}" stroke-width="1.2"/>',
    "crop": line("M7 2V17H22", N, 2) + line("M2 7H17V22", B, 2),
    "cmd-deselect": box(3.5, 3.5, 13, 13, B, 1.4, S).replace("/>", ' stroke-dasharray="2.4 1.8"/>') + line("M13.5 13.5L21 21M21 13.5L13.5 21", R, 2.2),
    "cmd-undo": line("M8.5 4L4 9L9.5 13M4.5 9H14A5.6 5.6 0 0 1 13 20", B, 2.2),
    "cmd-redo": line("M15.5 4L20 9L14.5 13M19.5 9H10A5.6 5.6 0 0 0 11 20", B, 2.2),
    "props-grid": line("M3 8H21M3 16H21M8 3V21M16 3V21", N, 1.5),
    "props-rulers": f'<path d="M3 3H21V9H9V21H3Z" fill="#f2c36b" stroke="#a8742a" stroke-width="1.2"/>' + line("M12 3.5V6M15 3.5V7M18 3.5V6M3.5 12H6M3.5 15H7M3.5 18H6", "#805010", 1.1),
    "layer-new": box(3, 3, 13, 13, D, 1.3, "#8fbde6") + line("M18.5 13V22M14 17.5H23", "#404040", 1.8),
    "trash": box(3, 3, 13, 13, D, 1.3, "#8fbde6") + line("M14.5 14.5L21.5 21.5M21.5 14.5L14.5 21.5", R, 2.2),
}
# the same shapes under other names
paintnet["shape-polygon"] = '<path d="M12 3L21 9.8L17.6 20.5H6.4L3 9.8Z" fill="#e8b25c" stroke="#a8742a" stroke-width="1.4"/>'

pdn_look = {  # Paint.NET style buttons that have no Standard icon: looks/paintnet/<name>.svg replaces looks/common/<name>.svg
    "hammer": line("M4 20.5L13 11.5", O, 3.4) + fill("M9 6L13 2.8Q17.5 3 21 8L17.4 11.6L15.2 9.4L13 11L9.5 7.5Z", N),
    "clock": ring(12, 12, 8.6, D, 1.7, W) + line("M12 7V12.3L15.8 14.5", N, 1.8),
    "layers2": box(3.5, 3.5, 12, 12, D, 1.2, S) + box(8.5, 8.5, 12, 12, D, 1.2, B),
    "gear": f'<g fill="{N}">' + "".join(f'<rect x="10.4" y="2.5" width="3.2" height="5" rx="0.8" transform="rotate({a} 12 12)"/>' for a in range(0, 360, 45)) + "</g>" + ring(12, 12, 4.8, N, 3.2),
    "help": dot(12, 12, 9.6, D) + line("M9.2 9.5A2.9 2.9 0 1 1 12 12.6V14.2", W, 1.9) + dot(12, 17.4, 1.3, W),
    "flask": fill("M9 3H15V4.5H14V9.5L20 19.5Q20.5 21 19 21H5Q3.5 21 4 19.5L10 9.5V4.5H9Z", D) + dot(10, 17, 1.4, W) + dot(14, 15, 1, W),
    "wheel": "".join(f'<path d="M12 12L{12+9*c1:.2f} {12+9*s1:.2f}A9 9 0 0 1 {12+9*c2:.2f} {12+9*s2:.2f}Z" fill="{col}"/>'
                     for (c1, s1, c2, s2, col) in [(0, -1, .866, -.5, "#e8463c"), (.866, -.5, .866, .5, "#c03bc0"), (.866, .5, 0, 1, "#5a4fd8"),
                                                   (0, 1, -.866, .5, "#2fa0d8"), (-.866, .5, -.866, -.5, "#48b848"), (-.866, -.5, 0, -1, "#f0b83c")]),
    "copy": box(3, 3, 13, 13, D, 1.3, "#8fbde6") + box(8, 8, 13, 13, D, 1.3, "#6aa6dc"),
    "merge": box(4, 2.5, 13, 8, N, 1.2, S) + line("M12 9V17M8.5 13.8L12 17.3L15.5 13.8M4 21H20", N, 1.7),
    "up": box(3, 3, 12, 12, N, 1.2, S) + line("M18 21V11M14.6 14.2L18 10.8L21.4 14.2", N, 1.8),
    "down": box(3, 3, 12, 12, N, 1.2, S) + line("M18 11V21M14.6 17.8L18 21.2L21.4 17.8", N, 1.8),
    "sliders": fill("M20.5 6.5A5 5 0 0 1 14 12L7 20.5A2.4 2.4 0 0 1 3.5 17L12 10A5 5 0 0 1 17.5 3.5L14.8 6.4L17.6 9.2Z", B),
    "fit": line("M8 3H3V8M16 3H21V8M21 16V21H16M8 21H3V16", D, 1.8) + box(7.5, 8.5, 9, 7, N, 1.3, S),
    "zoom-out": line("M15.6 15.6L21 21", N, 3) + ring(10.3, 10.3, 7, D, 1.7, S) + line("M7.3 10.3H13.3", D, 1.6),
    "zoom-in": line("M15.6 15.6L21 21", N, 3) + ring(10.3, 10.3, 7, D, 1.7, S) + line("M7.3 10.3H13.3M10.3 7.3V13.3", D, 1.6),
    "page-size": f'<path d="M9 3H17L20 6V17H9Z" fill="{W}" stroke="{N}" stroke-width="1.3"/>' + line("M5 5V21H18M3 7.5L5 5L7 7.5M15.5 19L18 21L15.5 23", B, 1.4),
    "cursor-pos": line("M3 7H21M7 3V21", N, 1.2, 'stroke-dasharray="2 1.6"') + box(9.5, 9.5, 11, 11, N, 1.3, W),
}

for folder, icons in (("common", common), ("paintnet", {**paintnet, **pdn_look})):
    (OUT / folder).mkdir(parents=True, exist_ok=True)
    for name, body in icons.items():
        (OUT / folder / f"{name}.svg").write_text(svg(body))
    print(folder, len(icons))
