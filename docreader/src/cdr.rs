//! CorelDRAW drawings (.cdr, .cmx). Their pages have (0, 0) in the middle and y pointing up.

use crate::out::{M, Out, Paths, common, map, scale_of, set, then};
use craft_cdr::model::*;
use craft_cdr::{Limits, Warning};
use serde_json::{Value, json};

pub fn read(bytes: &[u8], cmx: bool, out: &mut Out) -> Result<(), String> {
    let limits = Limits::default();
    let d = if cmx { craft_cdr::read_cmx(bytes, limits) } else { craft_cdr::read(bytes, limits) }.map_err(|e| match e {
        craft_cdr::Error::Version(v) => format!("This CorelDRAW file was saved by version {}, which can't be read here.", v / 100),
        e => format!("This CorelDRAW file could not be read ({e})."),
    })?;
    for w in &d.warnings {
        out.warn(match w {
            Warning::UnsupportedObjects => "Some objects or type formatting of this CorelDRAW file aren't supported and were left out.",
            Warning::UnsupportedFills => "Some pattern fills aren't supported: those shapes came in without them.",
            Warning::UnknownColors => "Some colors are kept in a way that isn't supported and show as black.",
            Warning::SpotLooks => "Some spot colors don't say how they look and show as black.",
            Warning::Arrowheads => "Some arrowheads were left out.",
            Warning::Envelopes => "Envelopes were left out: those shapes show their original form.",
            Warning::Lenses => "Lenses and some transparency effects were left out.",
            Warning::TooDeep => "Parts nested very deeply were left out.",
            Warning::Damaged => "Parts of this file are damaged and were left out.",
        });
    }
    if d.left_out.text > 0 {
        out.warn("Some type of this CorelDRAW file could not be read and was left out. In CorelDRAW, convert it to curves first, or export the drawing as PDF.");
    }
    let count = d.pages.len();
    for (i, page) in d.pages.iter().enumerate() {
        let (w, h) = page.size.or(d.page_size).filter(|(w, h)| *w > 0.0 && *h > 0.0).unwrap_or((612.0, 792.0));
        let m: M = [1.0, 0.0, 0.0, -1.0, w / 2.0, h / 2.0];
        let mut nodes = Vec::new();
        for (layer, master) in d.master.iter().rev().map(|l| (l, true)).chain(page.layers.iter().rev().map(|l| (l, false))) {
            if !matches!(layer.kind, LayerKind::Drawing | LayerKind::Desktop) || layer.objects.is_empty() {
                continue;
            }
            let kids = objects(&layer.objects, m, out)?;
            if kids.is_empty() {
                continue;
            }
            let mut g = json!({"t": "group", "kids": kids});
            let name = if layer.name.is_empty() { if master { "Master layer" } else { "Layer" } } else { layer.name.as_str() };
            common(&mut g, name, layer.flags.hidden, layer.flags.locked, 1.0, "");
            nodes.push(g);
        }
        let mut guides = Vec::new();
        for g in d.guides.iter().chain(page.layers.iter().chain(&d.master).flat_map(|l| &l.guides)) {
            let (x, y) = map(m, g.at.x, g.at.y);
            let turn = g.angle.rem_euclid(180.0);
            if turn < 0.01 || turn > 179.99 {
                guides.push(json!(["h", y]));
            } else if (turn - 90.0).abs() < 0.01 {
                guides.push(json!(["v", x]));
            }
        }
        let name = if count > 1 { format!("Page {}", i + 1) } else { String::new() };
        out.pages.push(json!({"name": name, "w": w, "h": h, "paper": true, "guides": guides, "nodes": nodes}));
    }
    out.finish(72.0)
}

fn objects(list: &[Object], page: M, out: &mut Out) -> Result<Vec<Value>, String> {
    let mut nodes = Vec::new();
    for o in list.iter().rev() {
        match o {
            Object::Shape(s) => nodes.push(shape(s, page, out)?),
            Object::Image(i) => nodes.push(image(i, page, out)?),
            Object::Text(t) => nodes.push(text(t, page)),
            Object::Group { objects: kids, flags } => {
                let kids = objects(kids, page, out)?;
                if !kids.is_empty() {
                    let mut g = json!({"t": "group", "kids": kids});
                    common(&mut g, "Group", flags.hidden, flags.locked, 1.0, "");
                    nodes.push(g);
                }
            }
            Object::Clip { container, objects: kids } => {
                let mut kids = objects(kids, page, out)?;
                let clip = path(&container.geometry, then(container.matrix.0, page));
                let mut fill = (**container).clone();
                fill.outline = None;
                let mut line = (**container).clone();
                line.fill = None;
                line.tiles = None;
                line.fountain = None;
                let mut all = Vec::new();
                if fill.fill.is_some() || fill.tiles.is_some() || fill.fountain.is_some() {
                    fill.flags = Flags::default();
                    all.push(shape(&fill, page, out)?);
                }
                all.append(&mut kids);
                let mut g = json!({"t": "group", "kids": all, "clip": clip});
                if line.outline.is_some() {
                    line.flags = Flags::default();
                    let s = shape(&line, page, out)?;
                    g = json!({"t": "group", "kids": [g, s]});
                }
                common(&mut g, "PowerClip", container.flags.hidden, container.flags.locked, 1.0, "");
                nodes.push(g);
            }
        }
    }
    Ok(nodes)
}

pub fn color(c: &Color) -> Value {
    match c {
        Color::Rgb(v) => json!({"rgb": v}),
        Color::Cmyk(v) => json!({"cmyk": v}),
        Color::Gray(ink) => json!({"gray": 1.0 - ink}),
        Color::Registration => json!({"cmyk": [1, 1, 1, 1]}),
        Color::Spot { tint, look, .. } => {
            let [r, g, b] = look.unwrap_or([0.0; 3]);
            let mix = |v: f32| 1.0 - (1.0 - v) * tint;
            json!({"rgb": [mix(r), mix(g), mix(b)]})
        }
    }
}

/// For the two colors of a black and white picture.
fn plain(c: &Color) -> [u8; 4] {
    let b = |v: f32| (v.clamp(0.0, 1.0) * 255.0).round() as u8;
    match c {
        Color::Rgb([r, g, bl]) => [b(*r), b(*g), b(*bl), 255],
        Color::Cmyk([c, m, y, k]) => [b((1.0 - c) * (1.0 - k)), b((1.0 - m) * (1.0 - k)), b((1.0 - y) * (1.0 - k)), 255],
        Color::Gray(ink) => [b(1.0 - ink), b(1.0 - ink), b(1.0 - ink), 255],
        Color::Registration => [0, 0, 0, 255],
        Color::Spot { tint, look, .. } => {
            let [r, g, bl] = look.unwrap_or([0.0; 3]);
            let mix = |v: f32| b(1.0 - (1.0 - v) * tint);
            [mix(r), mix(g), mix(bl), 255]
        }
    }
}

const ROUND: f64 = 0.5522847498;

fn sub_paths(p: &Path, to: &mut Paths) {
    for s in &p.subpaths {
        to.start((s.start.x, s.start.y));
        for seg in &s.segments {
            match seg {
                Segment::Line(p) => to.line((p.x, p.y)),
                Segment::Cubic(a, b, p) => to.cubic((a.x, a.y), (b.x, b.y), (p.x, p.y)),
            }
        }
        to.end(s.closed);
    }
}

fn path(g: &Geometry, m: M) -> Value {
    let mut p = Paths::new(m);
    match g {
        Geometry::Path(path) => sub_paths(path, &mut p),
        Geometry::Ellipse { w, h } => {
            let (rx, ry) = (w / 2.0, h / 2.0);
            let at = |x: f64, y: f64| (rx + x * rx, ry + y * ry);
            p.start(at(1.0, 0.0));
            p.cubic(at(1.0, ROUND), at(ROUND, 1.0), at(0.0, 1.0));
            p.cubic(at(-ROUND, 1.0), at(-1.0, ROUND), at(-1.0, 0.0));
            p.cubic(at(-1.0, -ROUND), at(-ROUND, -1.0), at(0.0, -1.0));
            p.cubic(at(ROUND, -1.0), at(1.0, -ROUND), at(1.0, 0.0));
            p.end(true);
        }
        Geometry::Rect { w, h, radii } => {
            // Around from (w, 0): the corner, the way in and the way out as directions.
            let (sx, sy) = (w.signum(), h.signum());
            let corners = [((*w, 0.0), (-sx, 0.0), (0.0, sy)), ((*w, *h), (0.0, -sy), (-sx, 0.0)), ((0.0, *h), (sx, 0.0), (0.0, -sy)), ((0.0, 0.0), (0.0, sy), (sx, 0.0))];
            let most = w.abs().min(h.abs()) / 2.0;
            for (i, ((x, y), back, on)) in corners.iter().enumerate() {
                let r = radii[i].abs().min(most);
                let a = (x + back.0 * r, y + back.1 * r);
                let b = (x + on.0 * r, y + on.1 * r);
                if i == 0 {
                    p.start(a);
                } else {
                    p.line(a);
                }
                if r > 0.0 {
                    let k = r * (1.0 - ROUND);
                    p.cubic((x + back.0 * k, y + back.1 * k), (x + on.0 * k, y + on.1 * k), b);
                }
            }
            let r = radii[0].abs().min(most);
            p.line((w - sx * r, 0.0));
            p.end(true);
        }
    }
    p.done()
}

fn stroke(o: &Outline, m: M) -> Value {
    let k = if o.scale_with { scale_of(m) } else { 1.0 };
    let w = o.width * k;
    json!({
        "paint": {"c": color(&o.color)}, "w": w,
        "cap": match o.cap { Cap::Butt => "butt", Cap::Round => "round", Cap::Square => "square" },
        "join": match o.join { Join::Miter => "miter", Join::Round => "round", Join::Bevel => "bevel" },
        // (lengths in the file are in outline widths)
        "dash": o.dashes.iter().map(|d| d * w).collect::<Vec<_>>(),
        "behind": o.behind_fill,
    })
}

fn shape(s: &Shape, page: M, out: &mut Out) -> Result<Value, String> {
    let m = then(s.matrix.0, page);
    let name = match s.geometry {
        Geometry::Path(_) => "Curve",
        Geometry::Rect { .. } => "Rectangle",
        Geometry::Ellipse { .. } => "Ellipse",
    };
    let mut n = json!({"t": "shape", "p": path(&s.geometry, m), "evenodd": !s.nonzero});
    if let Some(c) = &s.fill {
        set(&mut n, "fill", json!({"c": color(c)}));
    }
    if let Some(f) = &s.fountain {
        let g = fountain(f, &n["p"], s.matrix.0);
        set(&mut n, "fill", g);
    }
    if let Some(t) = &s.tiles {
        let img = raster(&t.raster, t.mono.as_ref(), out)?;
        let unit = [t.raster.width as f64, 0.0, 0.0, t.raster.height as f64, 0.0, 0.0];
        set(&mut n, "tile", json!({"image": img, "m": then(then(unit, t.matrix.0), page)}));
    }
    if let Some(o) = &s.outline {
        set(&mut n, "stroke", stroke(o, s.matrix.0));
        let heads = heads(s, o, m, page);
        if !heads.is_empty() {
            let mut kids = vec![n];
            kids.extend(heads);
            n = json!({"t": "group", "kids": kids});
        }
    }
    common(&mut n, name, s.flags.hidden, s.flags.locked, s.opacity as f64, &format!("{:?}", s.blend));
    Ok(n)
}

/// A fountain fill as a gradient. It spans the box around `p`, the shape's path on the page; `m` is the shape's own
/// matrix (y pointing up).
fn fountain(f: &Fountain, p: &Value, m: M) -> Value {
    let (mut x0, mut y0, mut x1, mut y1) = (f64::MAX, f64::MAX, f64::MIN, f64::MIN);
    for v in p.as_array().into_iter().flatten().filter_map(|s| s["p"].as_array()) {
        for q in v.chunks_exact(2) {
            let (x, y) = (q[0].as_f64().unwrap_or(0.0), q[1].as_f64().unwrap_or(0.0));
            (x0, y0, x1, y1) = (x0.min(x), y0.min(y), x1.max(x), y1.max(y));
        }
    }
    let (w, h) = ((x1 - x0).max(1e-3), (y1 - y0).max(1e-3));
    let (sin, cos) = f.angle.to_radians().sin_cos();
    let mut dir = (cos, sin);
    if f.turns {
        dir = (m[0] * cos + m[2] * sin, m[1] * cos + m[3] * sin);
    }
    let l = dir.0.hypot(dir.1);
    let (dx, dy) = if l > 1e-9 { (dir.0 / l, -dir.1 / l) } else { (cos, -sin) }; // (y down from here on)
    let middle = (x0 + w * (0.5 + f.center.0), y0 + h * (0.5 - f.center.1));
    let (kind, to) = match f.kind {
        FountainKind::Linear => {
            let half = (w * dx.abs() + h * dy.abs()) / 2.0 * (1.0 - 2.0 * f.edge);
            let (cx, cy) = (x0 + w / 2.0, y0 + h / 2.0);
            ("linear", [2.0 * half * dx, 2.0 * half * dy, -2.0 * half * dy, 2.0 * half * dx, cx - half * dx, cy - half * dy])
        }
        FountainKind::Conical => ("conical", [w * dx, w * dy, w * dy, -w * dx, middle.0, middle.1]),
        // (a square one comes in as a round one)
        FountainKind::Radial | FountainKind::Square => {
            let far = (middle.0 - x0).abs().max((x1 - middle.0).abs()).hypot((middle.1 - y0).abs().max((y1 - middle.1).abs()));
            let r = (far * (1.0 - 2.0 * f.edge)).max(1e-3);
            ("radial", [r, 0.0, 0.0, r, middle.0, middle.1])
        }
    };
    let mut stops: Vec<Value> = f.stops.iter().map(|(at, c)| json!({"o": at, "c": color(c), "mid": 0.5})).collect();
    if stops.len() == 2 && f.mid > 0.0 && f.mid < 1.0 {
        stops[0]["mid"] = json!(f.mid);
    }
    if kind == "radial" {
        // The start color lies outside.
        stops.reverse();
        for s in &mut stops {
            s["o"] = json!(1.0 - s["o"].as_f64().unwrap_or(0.0));
            s["mid"] = json!(1.0 - f.mid.clamp(0.05, 0.95));
        }
        if stops.len() != 2 {
            stops.iter_mut().for_each(|s| s["mid"] = json!(0.5));
        }
    } else if kind == "conical" {
        // From the angle both ways round to the other side.
        let half: Vec<Value> = stops.clone();
        stops = half.iter().map(|s| json!({"o": s["o"].as_f64().unwrap_or(0.0) / 2.0, "c": s["c"], "mid": 0.5})).collect();
        stops.extend(half.iter().rev().map(|s| json!({"o": 1.0 - s["o"].as_f64().unwrap_or(0.0) / 2.0, "c": s["c"], "mid": 0.5})));
    }
    json!({"g": {"kind": kind, "stops": stops, "m": to}})
}

/// Arrowheads as shapes of their own.
fn heads(s: &Shape, o: &Outline, m: M, page: M) -> Vec<Value> {
    let Geometry::Path(p) = &s.geometry else { return Vec::new() };
    let mut list = Vec::new();
    let place = |q: Pt| s.matrix.apply(q);
    let _ = m;
    for sub in p.subpaths.iter().filter(|q| !q.closed && !q.segments.is_empty()) {
        let mut points = vec![place(sub.start)];
        for seg in &sub.segments {
            match seg {
                Segment::Line(q) => points.push(place(*q)),
                Segment::Cubic(a, b, q) => points.extend([place(*a), place(*b), place(*q)]),
            }
        }
        // The direction at an end: from the nearest point that lies elsewhere.
        let toward = |mut from: Box<dyn Iterator<Item = &Pt> + '_>, end: Pt| {
            from.find(|q| (q.x - end.x).hypot(q.y - end.y) > 1e-6).map(|q| {
                let l = (end.x - q.x).hypot(end.y - q.y);
                ((end.x - q.x) / l, (end.y - q.y) / l)
            })
        };
        let (first, last) = (points[0], points[points.len() - 1]);
        let k = if o.scale_with { scale_of(s.matrix.0) } else { 1.0 } * o.width;
        for (head, end, dir, flip) in [
            (&s.arrowheads.start, first, toward(Box::new(points.iter()), first), -1.0),
            (&s.arrowheads.end, last, toward(Box::new(points.iter().rev()), last), 1.0),
        ] {
            let (Some(head), Some((dx, dy))) = (head, dir) else { continue };
            // x points out of the line's end, y to the left of the way the line runs.
            let (lx, ly) = (-dy * flip, dx * flip);
            let to: M = [dx * k, dy * k, lx * k, ly * k, end.x, end.y];
            let mut paths = Paths::new(then(to, page));
            sub_paths(&head.path, &mut paths);
            let mut n = json!({"t": "shape", "p": paths.done()});
            if head.path.subpaths.iter().any(|q| q.closed) {
                set(&mut n, "fill", json!({"c": color(&o.color)}));
            } else {
                set(&mut n, "stroke", json!({"paint": {"c": color(&o.color)}, "w": k}));
            }
            common(&mut n, "Arrowhead", false, false, 1.0, "");
            list.push(n);
        }
    }
    list
}

fn raster(r: &Raster, mono: Option<&Mono>, out: &mut Out) -> Result<Value, String> {
    let mut v = match &r.pixels {
        Pixels::Rgb(d) => out.image("rgb", r.width, r.height, d)?,
        Pixels::Cmyk(d) => out.image("cmyk", r.width, r.height, d)?,
        Pixels::Gray(d) => out.image("gray", r.width, r.height, d)?,
        Pixels::Lab(d) => out.image("lab", r.width, r.height, d)?,
        Pixels::Mono(d) => {
            let clear = [0u8; 4];
            let (ink, paper) = match mono {
                Some(m) => (m.foreground.as_ref().map_or(clear, plain), m.background.as_ref().map_or(clear, plain)),
                None => ([0, 0, 0, 255], [255; 4]),
            };
            let row = (r.width as usize).div_ceil(8);
            let mut px = Vec::with_capacity(r.width as usize * r.height as usize * 4);
            for y in 0..r.height as usize {
                for x in 0..r.width as usize {
                    let bit = d.get(y * row + x / 8).is_none_or(|b| b >> (7 - x % 8) & 1 != 0);
                    px.extend(if bit { paper } else { ink });
                }
            }
            out.image("rgba", r.width, r.height, &px)?
        }
    };
    if let Some(a) = &r.alpha {
        let name = out.file(a, "bin")?;
        set(&mut v, "alpha", json!(name));
    }
    Ok(v)
}

fn image(i: &Image, page: M, out: &mut Out) -> Result<Value, String> {
    let img = raster(&i.raster, i.mono.as_ref(), out)?;
    let unit = [i.raster.width as f64, 0.0, 0.0, i.raster.height as f64, 0.0, 0.0];
    let mut n = json!({"t": "image", "image": img, "m": then(then(unit, i.matrix.0), page)});
    common(&mut n, "Bitmap", i.flags.hidden, i.flags.locked, i.opacity as f64, &format!("{:?}", i.blend));
    Ok(n)
}

fn text(t: &Text, page: M) -> Value {
    let mut paras = Vec::new();
    let mut words = String::new();
    for p in &t.paragraphs {
        let mut runs = Vec::new();
        for r in &p.runs {
            if words.chars().count() < 40 {
                words.push_str(&r.text);
            }
            let mut v = json!({"s": r.text, "size": r.size.unwrap_or(24.0), "weight": r.weight, "italic": r.italic,
                "fill": r.fill.as_ref().map_or(json!({"gray": 0}), color)});
            if let Some(f) = &r.font {
                set(&mut v, "family", json!(f.as_ref()));
            }
            runs.push(v);
        }
        let align = match p.align {
            Align::None | Align::Left => "left",
            Align::Center => "center",
            Align::Right => "right",
            Align::Justify => "justify",
            Align::ForceJustify => "justifyall",
        };
        paras.push(json!({"align": align, "runs": runs}));
    }
    let up: M = [1.0, 0.0, 0.0, -1.0, 0.0, 0.0];
    let mut n = json!({"t": "text", "m": then(then(up, t.matrix.0), page), "paras": paras});
    if let Some((w, h)) = t.frame {
        set(&mut n, "box", json!([w, h]));
    }
    common(&mut n, "", t.flags.hidden, t.flags.locked, t.opacity as f64, &format!("{:?}", t.blend));
    n
}
