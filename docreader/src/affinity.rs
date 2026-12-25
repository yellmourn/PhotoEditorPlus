//! Affinity documents (.afphoto, .afdesign, .afpub, .af). Lengths are document pixels.

use crate::out::{M, Out, Paths, common, map, scale_of, set, then};
use craft_affinity::model::*;
use craft_affinity::paint::{self, Color, GradientKind, Paint, Stroke};
use serde_json::{Value, json};

pub fn read(bytes: &[u8], out: &mut Out) -> Result<(), String> {
    let d = craft_affinity::read(bytes, craft_affinity::Limits::default()).map_err(|e| match e {
        craft_affinity::Error::Unsupported(_) => format!("This Affinity file is of a kind that can't be read here ({e})."),
        _ => format!("This Affinity file could not be read ({e})."),
    })?;
    for w in &d.warnings {
        out.warn(sentence(w));
    }
    if let Some(icc) = &d.cmyk_profile {
        let name = out.file(icc, "icc")?;
        out.top.insert("cmyk".into(), json!(name));
    }
    out.top.insert("pixels".into(), json!(true));
    for (i, s) in d.spreads.iter().enumerate() {
        let b = s.bounds;
        let m: M = [1.0, 0.0, 0.0, 1.0, -b.x0, -b.y0];
        let nodes = nodes(&s.nodes, m, &d, s, out)?;
        let name = if d.spreads.len() > 1 { format!("Page {}", i + 1) } else { String::new() };
        out.pages.push(json!({"name": name, "w": b.x1 - b.x0, "h": b.y1 - b.y0, "paper": !s.transparent, "nodes": nodes}));
    }
    out.finish(if d.dpi > 0.0 { d.dpi } else { 72.0 })
}

fn nodes(list: &[Node], m: M, d: &Document, s: &Spread, out: &mut Out) -> Result<Vec<Value>, String> {
    let mut all = Vec::new();
    for n in list {
        if let Some(v) = node(n, m, d, s, out)? {
            all.push(v);
        }
    }
    Ok(all)
}

fn node(n: &Node, m: M, d: &Document, s: &Spread, out: &mut Out) -> Result<Option<Value>, String> {
    let kids = nodes(&n.children, m, d, s, out)?;
    let mut kind = "";
    let mut v = match &n.kind {
        Kind::Layer | Kind::Group => {
            kind = if matches!(n.kind, Kind::Layer) { "Layer" } else { "Group" };
            json!({"t": "group", "kids": kids})
        }
        Kind::Artboard { rect, path: outline, background, strokes, .. } => {
            kind = "Artboard";
            let (x, y) = map(m, rect.x0, rect.y0);
            let mut v = json!({"t": "group", "kids": kids, "board": [x, y, rect.x1 - rect.x0, rect.y1 - rect.y0]});
            for (i, p) in background.iter().enumerate() {
                if i == 0 && matches!(p, Paint::Solid(_)) {
                    set(&mut v, "fill", paint(p, m));
                } else if let Some(k) = v["kids"].as_array_mut()
                    && !matches!(p, Paint::None)
                {
                    k.insert(i.min(k.len()), json!({"t": "shape", "p": path(outline, m), "fill": paint(p, m), "name": "Background"}));
                }
            }
            for st in strokes {
                if let Some(k) = v["kids"].as_array_mut() {
                    k.push(json!({"t": "shape", "p": path(outline, m), "stroke": stroke(st, m, 1.0), "name": "Outline"}));
                }
            }
            v
        }
        Kind::Shape { path: p, fills, strokes, even_odd } => {
            kind = "Curve";
            shape(p, fills, strokes, *even_odd, kids, m)
        }
        Kind::Text(t) => {
            let v = text(t, m);
            with_kids(v, kids)
        }
        Kind::Table(t) => {
            kind = "Table";
            table(t, m)
        }
        Kind::Image(i) => {
            kind = "Pixel";
            let v = image(i, m, out)?;
            with_kids(v, kids)
        }
        Kind::MasterInstance { master, page, master_page, .. } => {
            kind = "Master";
            let Some(from) = d.masters.get(*master) else { return Ok(None) };
            let (Some(a), Some(b)) = (from.pages.get(*master_page), s.pages.get(*page)) else { return Ok(None) };
            let to: M = then([1.0, 0.0, 0.0, 1.0, b.x0 - a.x0, b.y0 - a.y0], m);
            // (a master may use other masters, but never itself)
            let list: Vec<Node> = from.nodes.iter().filter(|k| !matches!(k.kind, Kind::MasterInstance { .. })).cloned().collect();
            json!({"t": "group", "kids": nodes(&list, to, d, from, out)?})
        }
        Kind::Unsupported => {
            if kids.is_empty() {
                return Ok(None);
            }
            kind = "Group";
            json!({"t": "group", "kids": kids})
        }
    };
    if let Some(p) = &n.mask {
        if v.get("clip").is_some() {
            v = json!({"t": "group", "kids": [v]});
        }
        set(&mut v, "clip", path(p, m));
    }
    if let Some(p) = &n.pixel_mask {
        let img = image(p, m, out)?;
        set(&mut v, "mask", json!({"image": img["image"], "m": img["m"]}));
    }
    let fx: Vec<Value> = n.effects.iter().map(|e| effect(e, m)).collect();
    if !fx.is_empty() {
        set(&mut v, "fx", Value::Array(fx));
    }
    let name = if n.name.is_empty() { kind } else { &n.name };
    common(&mut v, name, !n.visible, n.locked, n.opacity, &format!("{:?}", n.blend));
    Ok(Some(v))
}

/// Pictures and type can hold layers too: those are cut off by them.
fn with_kids(v: Value, kids: Vec<Value>) -> Value {
    if kids.is_empty() {
        return v;
    }
    json!({"t": "group", "kids": std::iter::once(v).chain(kids).collect::<Vec<_>>(), "clipkids": true})
}

fn shape(p: &Path, fills: &[Paint], strokes: &[Stroke], even_odd: bool, kids: Vec<Value>, m: M) -> Value {
    let line = path(p, m);
    let fills: Vec<&Paint> = fills.iter().filter(|f| !matches!(f, Paint::None)).collect();
    let strokes: Vec<&Stroke> = strokes.iter().filter(|s| !matches!(s.paint, Paint::None) && s.width > 0.0).collect();
    let one = |fill: Option<&Paint>, st: Option<&Stroke>| {
        let mut v = json!({"t": "shape", "p": line, "evenodd": even_odd});
        if let Some(f) = fill {
            set(&mut v, "fill", paint(f, m));
        }
        if let Some(s) = st {
            set(&mut v, "stroke", stroke(s, m, 1.0));
        }
        v
    };
    if kids.is_empty() && fills.len() <= 1 && strokes.len() <= 1 {
        return one(fills.first().copied(), strokes.first().copied());
    }
    let mut all: Vec<Value> = strokes.iter().filter(|s| s.behind).map(|s| one(None, Some(s))).collect();
    let mut inside: Vec<Value> = fills.iter().map(|f| one(Some(f), None)).collect();
    if kids.is_empty() {
        all.append(&mut inside);
    } else {
        inside.extend(kids);
        all.push(json!({"t": "group", "kids": inside, "clip": line, "name": "Inside"}));
    }
    all.extend(strokes.iter().filter(|s| !s.behind).map(|s| one(None, Some(s))));
    if all.len() == 1 && all[0]["t"] == "group" {
        return all.remove(0);
    }
    json!({"t": "group", "kids": all})
}

fn path(p: &Path, m: M) -> Value {
    let mut to = Paths::new(m);
    let q = |p: Point| (p.x, p.y);
    for s in &p.subpaths {
        to.start(q(s.start));
        for [a, b, c] in &s.segments {
            to.cubic(q(*a), q(*b), q(*c));
        }
        to.end(s.closed);
    }
    to.done()
}

fn color(c: &Color) -> Value {
    match c {
        Color::Rgb { r, g, b, a } => json!({"rgb": [r, g, b], "a": a}),
        Color::Cmyk { c, m, y, k, a } => json!({"cmyk": [c, m, y, k], "a": a}),
        Color::Gray { v, a } => json!({"gray": v, "a": a}),
        Color::Lab { l, a, b, alpha } => json!({"lab": [l, a, b], "a": alpha}),
    }
}

fn paint(p: &Paint, m: M) -> Value {
    match p {
        Paint::None => Value::Null,
        Paint::Solid(c) => json!({"c": color(c)}),
        Paint::Gradient(g) => gradient(g, m),
    }
}

fn gradient(g: &paint::Gradient, m: M) -> Value {
    let stops: Vec<Value> = g.stops.iter().map(|s| json!({"o": s.offset, "c": color(&s.color), "mid": s.half_point()})).collect();
    let kind = match g.kind {
        GradientKind::Linear => "linear",
        GradientKind::Radial => "radial",
        GradientKind::Conical => "conical",
    };
    json!({"g": {"kind": kind, "stops": stops, "m": then(g.transform.0, m)}})
}

fn stroke(s: &Stroke, m: M, k: f64) -> Value {
    let (dash, phase) = s.dash.clone().unwrap_or_default();
    json!({
        "paint": paint(&s.paint, m), "w": s.width * k,
        "cap": match s.cap { paint::Cap::Butt => "butt", paint::Cap::Round => "round", paint::Cap::Square => "square" },
        "join": match s.join { paint::Join::Miter => "miter", paint::Join::Round => "round", paint::Join::Bevel => "bevel" },
        "miter": s.miter_limit,
        "align": match s.align { paint::Align::Center => "center", paint::Align::Inside => "inside", paint::Align::Outside => "outside" },
        "dash": dash, "phase": phase, "behind": s.behind,
    })
}

fn image(i: &Image, m: M, out: &mut Out) -> Result<Value, String> {
    let img = match &i.pixels {
        Pixels::Rgba8(d) => out.image("rgba", i.width, i.height, d)?,
        Pixels::Cmyka8(d) => out.image("cmyka", i.width, i.height, d)?,
        Pixels::Encoded(d) => out.image("file", i.width, i.height, d)?,
    };
    let unit = [i.width as f64, 0.0, 0.0, i.height as f64, 0.0, 0.0];
    Ok(json!({"t": "image", "image": img, "m": then(then(unit, i.transform.0), m)}))
}

fn paras(runs: &[TextRun]) -> Vec<Value> {
    let mut paras: Vec<Value> = Vec::new();
    let mut now: Vec<Value> = Vec::new();
    let head = |p: &Paragraph, runs: Vec<Value>| {
        json!({"align": match p.align { Align::Left => "left", Align::Center => "center", Align::Right => "right", Align::Justify => "justify" },
            "left": p.left, "right": p.right, "first": p.first - p.left, "before": p.space_before, "after": p.space_after, "runs": runs})
    };
    let mut last = Paragraph::default();
    for r in runs {
        let text = r.text.replace("\r\n", "\n").replace(['\r', '\u{2029}'], "\n");
        for (i, piece) in text.split('\n').enumerate() {
            if i > 0 {
                paras.push(head(&last, std::mem::take(&mut now)));
            }
            last = r.paragraph;
            if piece.is_empty() && i > 0 {
                continue;
            }
            let mut v = json!({"s": piece, "family": r.family, "ps": r.postscript, "weight": r.weight, "italic": r.italic, "size": r.size,
                "track": r.tracking * 1000.0, "hs": r.h_scale * 100.0, "caps": r.all_caps, "under": r.underline, "strike": r.strikethrough});
            let lead = r.leading.or(r.paragraph.leading).or((r.paragraph.auto_leading - 1.0).abs().gt(&0.001).then_some(r.size * 1.2 * r.paragraph.auto_leading));
            if let Some(l) = lead {
                set(&mut v, "lead", json!(l));
            }
            match &r.fill {
                Paint::Solid(c) => set(&mut v, "fill", color(c)),
                Paint::Gradient(g) => {
                    if let Some(s) = g.stops.first() {
                        set(&mut v, "fill", color(&s.color));
                    }
                }
                Paint::None => {
                    if let Some(Paint::Solid(c)) = r.stroke.as_ref().map(|s| &s.paint) {
                        set(&mut v, "fill", color(c));
                    }
                }
            }
            now.push(v);
        }
    }
    if !now.is_empty() || paras.is_empty() {
        paras.push(head(&last, now));
    }
    paras
}

fn text(t: &Text, m: M) -> Value {
    let list = paras(&t.runs);
    match &t.frame {
        None => json!({"t": "text", "m": then([1.0, 0.0, 0.0, 1.0, t.anchor.x, t.anchor.y], then(t.transform.0, m)), "paras": list}),
        Some(f) => framed(*f, t.transform.0, t.text_transform.0, m, list),
    }
}

/// Type in a frame: the frame follows `frame_m`, the letters the straight part of `text_m`.
fn framed(f: Rect, frame_m: M, text_m: M, m: M, list: Vec<Value>) -> Value {
    let (x, y) = map(frame_m, f.x0, f.y0);
    let long = |a: f64, b: f64| a.hypot(b).max(1e-9);
    let w = (f.x1 - f.x0) * long(frame_m[0], frame_m[1]) / long(text_m[0], text_m[1]);
    let h = (f.y1 - f.y0) * long(frame_m[2], frame_m[3]) / long(text_m[2], text_m[3]);
    json!({"t": "text", "m": then([text_m[0], text_m[1], text_m[2], text_m[3], x, y], m), "box": [w, h], "paras": list})
}

fn table(t: &Table, m: M) -> Value {
    let mut kids = Vec::new();
    let to = then(t.transform.0, m);
    let k = scale_of(t.transform.0);
    let cols = t.ncols();
    for (i, c) in t.cells.iter().enumerate() {
        if c.merged_left || c.runs.iter().all(|r| r.text.trim().is_empty()) || cols == 0 {
            continue;
        }
        let (col, row) = (i % cols, i / cols);
        let end = (col + 1..cols).take_while(|n| t.cells.get(row * cols + n).is_some_and(|c| c.merged_left)).last().unwrap_or(col);
        let (Some(x0), Some(x1), Some(y0), Some(y1)) = (t.columns.get(col), t.columns.get(end + 1), t.rows.get(row), t.rows.get(row + 1)) else { continue };
        let r = Rect { x0: x0 + c.inset[0], y0: y0 + c.inset[1], x1: x1 - c.inset[2], y1: y1 - c.inset[3] };
        let mut v = framed(r, t.transform.0, t.text_transform.0, m, paras(&c.runs));
        set(&mut v, "valign", json!(match c.valign { VAlign::Top => "top", VAlign::Center => "center", VAlign::Bottom => "bottom" }));
        kids.push(v);
    }
    let mut line = |s: &Option<Stroke>, a: (f64, f64), b: (f64, f64)| {
        let Some(s) = s.as_ref().filter(|s| s.width > 0.0 && !matches!(s.paint, Paint::None)) else { return };
        let mut p = Paths::new(to);
        p.start(a);
        p.line(b);
        p.end(false);
        kids.push(json!({"t": "shape", "p": p.done(), "stroke": stroke(s, m, k), "name": "Line"}));
    };
    for (i, s) in t.vertical.iter().enumerate() {
        let (row, col) = (i / (cols + 1), i % (cols + 1));
        if let (Some(x), Some(y0), Some(y1)) = (t.columns.get(col), t.rows.get(row), t.rows.get(row + 1)) {
            line(s, (*x, *y0), (*x, *y1));
        }
    }
    for (i, s) in t.horizontal.iter().enumerate().filter(|_| cols > 0) {
        let (row, col) = (i / cols, i % cols);
        if let (Some(y), Some(x0), Some(x1)) = (t.rows.get(row), t.columns.get(col), t.columns.get(col + 1)) {
            line(s, (*x0, *y), (*x1, *y));
        }
    }
    json!({"t": "group", "kids": kids})
}

fn effect(e: &Effect, m: M) -> Value {
    // Angles come out as degrees the light comes from, counterclockwise with y up.
    let light = |a: f64| 180.0 - a.to_degrees();
    let blend = |b: &Blend| format!("{b:?}").to_lowercase();
    match e {
        Effect::DropShadow { color: c, opacity, radius, distance, angle } => {
            json!({"k": "dropshadow", "c": color(c), "opacity": opacity, "size": radius, "distance": distance, "angle": light(*angle)})
        }
        Effect::InnerShadow { color: c, opacity, radius, distance, angle } => {
            json!({"k": "innershadow", "c": color(c), "opacity": opacity, "size": radius, "distance": distance, "angle": light(*angle)})
        }
        Effect::OuterGlow { color: c, opacity, radius } => json!({"k": "outerglow", "c": color(c), "opacity": opacity, "size": radius}),
        Effect::Outline { color: c, opacity, width, align } => {
            let align = ["outside", "inside", "center"][usize::from(*align).min(2)];
            json!({"k": "stroke", "c": color(c), "opacity": opacity, "size": width, "align": align})
        }
        Effect::Bevel { size, depth, angle, highlight, highlight_opacity, shadow, shadow_opacity, inner } => json!({"k": "bevel", "size": size,
            "depth": depth / 5.0, "angle": angle.to_degrees(), "light": color(highlight), "lightopacity": highlight_opacity, "shade": color(shadow),
            "shadeopacity": shadow_opacity, "inner": inner}),
        Effect::ColorOverlay { color: c, opacity, blend: b } => json!({"k": "coloroverlay", "c": color(c), "opacity": opacity, "blend": blend(b)}),
        Effect::GradientOverlay { gradient: g, opacity, blend: b } => {
            json!({"k": "gradientoverlay", "g": gradient(g, m)["g"], "opacity": opacity, "blend": blend(b)})
        }
    }
}

/// "blur effects (left out) (3×)" becomes "Blur effects: left out."
fn sentence(w: &str) -> String {
    let mut w = w.trim();
    if let Some((head, count)) = w.rsplit_once(" (") {
        if count.ends_with("×)") {
            w = head;
        }
    }
    let (what, how) = match w.split_once(" (") {
        Some((what, how)) => (what, how.trim_end_matches(')')),
        None => (w, "not brought over"),
    };
    let mut c = what.chars();
    let what: String = c.next().into_iter().flat_map(char::to_uppercase).chain(c).collect();
    format!("{what}: {how}.").replace("colour", "color").replace("Colour", "Color").replace(" imported", " brought in").replace("grey", "gray")
}
