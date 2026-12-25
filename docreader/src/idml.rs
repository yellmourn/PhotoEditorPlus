//! InDesign documents (.indd, .indt through its exchange form) and .idml packages. Lengths are points.

use crate::out::{M, Out, Paths, common, map, set, then};
use craft_idml::model::{ObjectStyleStack, Values};
use craft_xml::{El, Local, Node};
use serde_json::{Value, json};
use std::collections::HashMap;
use std::path::Path;

pub fn read_indd(bytes: &[u8], path: &Path, out: &mut Out) -> Result<(), String> {
    let name = path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    let done = indd::convert(bytes, &name).map_err(|e| match e {
        indd::Error::Unsupported(_) => format!("This InDesign document can't be read here ({e}). In InDesign, save it as an IDML file and open that one."),
        _ => format!("This InDesign document could not be read ({e}). If InDesign opens it, save it there as an IDML file and open that one."),
    })?;
    if !done.warnings.is_empty() {
        out.warn("Some details of this InDesign document aren't known and were left out.");
    }
    let mut previews = HashMap::new();
    for p in &done.previews {
        let file = out.image("file", 0, 0, &p.data)?;
        for g in &p.graphics {
            previews.insert(g.clone(), file.clone());
        }
    }
    read(&done.idml, path, previews, out)
}

pub fn read_idml(bytes: &[u8], path: &Path, out: &mut Out) -> Result<(), String> {
    read(bytes, path, HashMap::new(), out)
}

/// The page picture InDesign keeps in the notes of the file.
pub fn indd_preview(bytes: &[u8]) -> Option<Vec<u8>> {
    let container = indd::Container::parse(bytes).ok()?;
    let packet = String::from_utf8_lossy(container.xmp().ok()??).into_owned();
    // The largest one.
    let mut best: Option<&str> = None;
    for (open, close) in [("<xmpGImg:image>", "</xmpGImg:image>"), ("<xapGImg:image>", "</xapGImg:image>")] {
        for part in packet.split(open).skip(1) {
            let data = part.split(close).next().unwrap_or_default();
            if best.is_none_or(|b| b.len() < data.len()) {
                best = Some(data);
            }
        }
    }
    let data = craft_idml::value::base64_decode(&best?.replace("&#xA;", "").replace("&#xa;", "").replace(char::is_whitespace, ""));
    (data.len() > 100).then_some(data)
}

struct Doc<'a> {
    colors: HashMap<String, Value>,
    gradients: HashMap<String, (bool, Vec<Value>)>,
    dashes: HashMap<String, (String, Vec<f64>)>,
    object_styles: Vec<El>,
    para: HashMap<String, El>,
    chars: HashMap<String, El>,
    stories: HashMap<String, &'a El>,
    layers: Vec<(String, String, bool, bool)>, // id, name, hidden, locked: top first
    masters: HashMap<String, &'a El>,
    previews: HashMap<String, Value>,
    folder: std::path::PathBuf,
    missing: usize,
}

fn read(bytes: &[u8], path: &Path, previews: HashMap<String, Value>, out: &mut Out) -> Result<(), String> {
    let mut package = craft_idml::Package::open(bytes).map_err(|e| format!("This InDesign file is damaged ({e})."))?;
    let doc = package.document().map_err(|e| format!("This InDesign file is damaged ({e})."))?;
    let mut d = Doc {
        colors: HashMap::new(),
        gradients: HashMap::new(),
        dashes: HashMap::new(),
        object_styles: Vec::new(),
        para: HashMap::new(),
        chars: HashMap::new(),
        stories: HashMap::new(),
        layers: Vec::new(),
        masters: HashMap::new(),
        previews,
        folder: path.parent().map(Into::into).unwrap_or_default(),
        missing: 0,
    };
    for s in craft_idml::model::stroke_styles(&doc.top) {
        if let Some(id) = s.values.self_id() {
            d.dashes.insert(id.into(), (s.values.name().unwrap_or_default().into(), s.dash_array()));
        }
    }
    let swatches = craft_idml::model::swatches(&doc.top);
    let mut tints = Vec::new();
    for s in &swatches {
        let Some(id) = s.values.self_id() else { continue };
        use craft_idml::model::{ColorSpace, SwatchKind};
        match s.kind {
            SwatchKind::Gradient => {}
            SwatchKind::Color => {
                let v = s.color_value();
                let at = |i: usize| v.get(i).copied().unwrap_or(0.0);
                let c = match s.space() {
                    ColorSpace::Cmyk => json!({"cmyk": [at(0) / 100.0, at(1) / 100.0, at(2) / 100.0, at(3) / 100.0]}),
                    ColorSpace::Rgb => json!({"rgb": [at(0) / 255.0, at(1) / 255.0, at(2) / 255.0]}),
                    ColorSpace::Lab => json!({"lab": [at(0), at(1), at(2)]}),
                    ColorSpace::MixedInk => json!({"gray": 0}),
                };
                d.colors.insert(id.into(), c);
            }
            _ => {
                if let (Some(base), Some(tint)) = (s.base_color(), s.tint_value()) {
                    tints.push((id.to_string(), base.to_string(), tint));
                }
            }
        }
    }
    for (id, base, tint) in tints {
        if let Some(c) = d.colors.get(&base).map(|c| tinted(c, tint)) {
            d.colors.insert(id, c);
        }
    }
    for s in &swatches {
        if let (craft_idml::model::SwatchKind::Gradient, Some(id)) = (s.kind, s.values.self_id()) {
            let stops = s.stops_in_order();
            let count = stops.len().max(2) as f64 - 1.0;
            // (a stop says where the blend from the one before it is half way)
            let list = stops.iter().enumerate().map(|(i, t)| {
                let color = t.color.as_ref().and_then(|c| d.colors.get(c)).cloned().unwrap_or(json!({"gray": 1}));
                let mid = stops.get(i + 1).and_then(|n| n.midpoint).unwrap_or(50.0) / 100.0;
                json!({"o": t.location.unwrap_or(i as f64 / count * 100.0) / 100.0, "c": color, "mid": mid})
            });
            let list = list.collect();
            d.gradients.insert(id.into(), (s.radial(), list));
        }
    }
    for g in craft_idml::model::style_groups(&doc.top) {
        for (_, s) in g.styles() {
            let el = s.to_el();
            let id = s.values.self_id().unwrap_or_default().to_string();
            match el.local() {
                "ParagraphStyle" => _ = d.para.insert(id, el),
                "CharacterStyle" => _ = d.chars.insert(id, el),
                "ObjectStyle" => d.object_styles.push(el),
                _ => {}
            }
        }
    }
    let mut spreads = Vec::new();
    for el in &doc.top {
        let id = el.attr("Self").unwrap_or_default().to_string();
        match el.local() {
            "Layer" => {
                let v = Values::of(el);
                d.layers.push((id, v.name().unwrap_or("Layer").to_string(), !v.visible(), v.locked()));
            }
            "Story" => _ = d.stories.insert(id, el),
            "MasterSpread" => _ = d.masters.insert(id, el),
            "Spread" => spreads.push(el),
            _ => {}
        }
    }
    let prefs = doc.top.iter().find(|e| e.local() == "DocumentPreference");
    if prefs.and_then(|p| p.attr("FacingPages")) == Some("true") {
        out.top.insert("facing".into(), json!(true));
        let cover = spreads.first().is_none_or(|s| s.children(Local("Page")).count() == 1);
        out.top.insert("cover".into(), json!(cover));
    }
    for s in spreads {
        spread(s, &mut d, out)?;
    }
    if out.pages.is_empty() {
        return Err("This InDesign file holds no pages.".into());
    }
    if d.missing > 0 {
        out.warn(format!("{} placed pictures are files of their own that aren't here: they show the small preview InDesign kept, or nothing. Put the pictures next to the document and open it again.", d.missing));
    }
    out.finish(72.0)
}

fn tinted(c: &Value, percent: f64) -> Value {
    if !(0.0..100.0).contains(&percent) {
        return c.clone();
    }
    let k = percent / 100.0;
    let list = |key: &str| c[key].as_array().map(|a| a.iter().map(|v| v.as_f64().unwrap_or(0.0)).collect::<Vec<_>>());
    if let Some(v) = list("cmyk") {
        return json!({"cmyk": v.iter().map(|v| v * k).collect::<Vec<_>>()});
    }
    if let Some(v) = list("rgb") {
        return json!({"rgb": v.iter().map(|v| 1.0 - (1.0 - v) * k).collect::<Vec<_>>()});
    }
    if let Some(v) = list("lab") {
        return json!({"lab": [100.0 - (100.0 - v[0]) * k, v[1] * k, v[2] * k]});
    }
    json!({"gray": 1.0 - (1.0 - c["gray"].as_f64().unwrap_or(0.0)) * k})
}

fn items(el: &El) -> impl Iterator<Item = &El> {
    el.elements().filter(|e| {
        matches!(e.local(), "Rectangle" | "Oval" | "Polygon" | "GraphicLine" | "TextFrame" | "Group" | "Button" | "MultiStateObject" | "SplineItem" | "FormField"
            | "CheckBox" | "ComboBox" | "ListBox" | "RadioButton" | "TextBox" | "SignatureField" | "EPSText")
    })
}

fn page_rect(p: &El) -> Option<([f64; 4], M)> {
    let v = Values::of(p);
    let b = craft_idml::value::nums(v.get("GeometricBounds")?);
    (b.len() == 4).then(|| ([b[0], b[1], b[2], b[3]], v.item_transform()))
}

/// The upright box around an item, in the space `m` leads to.
fn reach(el: &El, m: M, r: &mut Option<[f64; 4]>, depth: usize) {
    let m = then(Values::of(el).item_transform(), m);
    if let Some(b) = geometry(el).as_ref().and_then(|g| g.bounds()) {
        for (x, y) in [(b[1], b[0]), (b[3], b[0]), (b[1], b[2]), (b[3], b[2])] {
            let (x, y) = map(m, x, y);
            let q = r.get_or_insert([x, y, x, y]);
            *q = [q[0].min(x), q[1].min(y), q[2].max(x), q[3].max(y)];
        }
    }
    if depth < 60 {
        for k in items(el) {
            reach(k, m, r, depth + 1);
        }
    }
}

fn geometry(el: &El) -> Option<craft_idml::model::PathGeometry> {
    let g = el.child(Local("Properties"))?.child(Local("PathGeometry"))?;
    Some(craft_idml::model::PathGeometry::from_el(g))
}

fn spread(s: &El, d: &mut Doc, out: &mut Out) -> Result<(), String> {
    let pages: Vec<&El> = s.children(Local("Page")).collect();
    let show_masters = s.attr("ShowMasterItems") != Some("false");
    for page in &pages {
        let Some((b, pm)) = page_rect(page) else { continue };
        let (w, h) = (b[3] - b[1], b[2] - b[0]);
        if !(w > 0.0 && h > 0.0) {
            continue;
        }
        let corner = map(pm, b[1], b[0]);
        // Everything on a spread is placed in the spread's own space.
        let m: M = [1.0, 0.0, 0.0, 1.0, -corner.0, -corner.1];
        let touches = |el: &El, m: M| {
            let mut r = None;
            reach(el, m, &mut r, 0);
            r.is_some_and(|r| r[0] < w - 0.01 && r[2] > 0.01 && r[1] < h - 0.01 && r[3] > 0.01)
        };
        let mut list: Vec<(&El, M, bool)> = Vec::new();
        let index = pages.iter().position(|p| std::ptr::eq(*p, *page)).unwrap_or(0);
        if show_masters && let Some(master) = page.attr("AppliedMaster").and_then(|id| d.masters.get(id)) {
            // Masters may themselves use a master: the lowest first.
            let mut chain = vec![*master];
            while let Some(next) = chain.last().and_then(|m| m.children(Local("Page")).next()).and_then(|p| p.attr("AppliedMaster")).and_then(|id| d.masters.get(id)) {
                if chain.len() > 8 || chain.iter().any(|c| std::ptr::eq(*c, *next)) {
                    break;
                }
                chain.push(next);
            }
            let replaced: Vec<&str> = page.attr("OverrideList").unwrap_or_default().split_whitespace().collect();
            for master in chain.into_iter().rev() {
                let mp: Vec<&El> = master.children(Local("Page")).collect();
                // A lone right hand page uses the right hand side of a facing master.
                let side = if pages.len() == 1 && mp.len() == 2 { usize::from(s.attr("BindingLocation") == Some("0")) } else { index.min(mp.len().max(1) - 1) };
                let Some((mb, mm)) = mp.get(side).and_then(|p| page_rect(p)) else { continue };
                let c = map(mm, mb[1], mb[0]);
                let to: M = [1.0, 0.0, 0.0, 1.0, -c.0, -c.1];
                for el in items(master) {
                    if !el.attr("Self").is_some_and(|id| replaced.contains(&id)) && touches(el, to) {
                        list.push((el, to, true));
                    }
                }
            }
        }
        for el in items(s) {
            if touches(el, m) {
                list.push((el, m, false));
            }
        }
        let mut layers = Vec::new();
        for (id, name, hidden, locked) in d.layers.clone().into_iter().rev() {
            let mut kids = Vec::new();
            for (el, m, master) in &list {
                if el.attr("ItemLayer").unwrap_or_default() == id
                    && let Some(mut v) = item(el, *m, d, out, 0)?
                {
                    if *master {
                        set(&mut v, "master", json!(true));
                    }
                    kids.push(v);
                }
            }
            if !kids.is_empty() {
                let mut g = json!({"t": "group", "kids": kids});
                common(&mut g, &name, hidden, locked, 1.0, "");
                layers.push(g);
            }
        }
        for (el, m, _) in &list {
            if !d.layers.iter().any(|l| Some(l.0.as_str()) == el.attr("ItemLayer")) {
                layers.extend(item(el, *m, d, out, 0)?);
            }
        }
        let guides: Vec<Value> = page
            .children(Local("Guide"))
            .filter_map(|g| Some(json!([if g.attr("Orientation") == Some("Horizontal") { "h" } else { "v" }, g.attr_f64("Location")?])))
            .collect();
        let name = page.attr("Name").map(|n| format!("Page {n}")).unwrap_or_default();
        out.pages.push(json!({"name": name, "w": w, "h": h, "paper": true, "guides": guides, "nodes": layers}));
    }
    Ok(())
}

/// Looks a setting up in the item and then its styles, nearest first.
struct Look<'a> {
    list: Vec<&'a El>,
}

impl Look<'_> {
    fn get(&self, key: &str) -> Option<String> {
        self.list.iter().find_map(|e| Values::of(e).value(key))
    }
    fn num(&self, key: &str) -> Option<f64> {
        self.get(key)?.parse().ok().filter(|v: &f64| v.is_finite())
    }
    fn on(&self, key: &str) -> bool {
        self.get(key).as_deref() == Some("true")
    }
    /// The same for a child element's setting, such as TextFramePreference.
    fn inner(&self, child: &str, key: &str) -> Option<String> {
        self.list.iter().find_map(|e| Values::of(e.child(Local(child))?).value(key))
    }
}

fn paint(look: &Look, what: &str, d: &Doc, el: &El, m: M) -> Option<Value> {
    let id = look.get(&format!("{what}Color"))?;
    let tint = look.num(&format!("{what}Tint")).unwrap_or(-1.0);
    if let Some(c) = d.colors.get(&id) {
        return (id != "Swatch/None").then(|| json!({"c": tinted(c, tint)}));
    }
    let (radial, stops) = d.gradients.get(&id)?;
    let b = geometry(el)?.bounds()?;
    let own = |k: &str| Values::of(el).pair(&format!("Gradient{what}{k}"));
    let angle = look.num(&format!("Gradient{what}Angle")).unwrap_or(0.0).to_radians();
    let length = look.num(&format!("Gradient{what}Length")).filter(|l| *l > 0.0);
    let (w, h) = (b[3] - b[1], b[2] - b[0]);
    let (dx, dy) = (angle.cos(), -angle.sin());
    let (start, length) = match (own("Start"), length) {
        (Some(s), Some(l)) => ((s[0], s[1]), l),
        _ if *radial => (((b[1] + b[3]) / 2.0, (b[0] + b[2]) / 2.0), w.hypot(h) / 2.0),
        _ => {
            let l = (w * dx).abs() + (h * dy).abs();
            (((b[1] + b[3]) / 2.0 - dx * l / 2.0, (b[0] + b[2]) / 2.0 - dy * l / 2.0), l)
        }
    };
    let to: M = [dx * length, dy * length, -dy * length, dx * length, start.0, start.1];
    Some(json!({"g": {"kind": if *radial { "radial" } else { "linear" }, "stops": stops, "m": then(to, m)}}))
}

fn item(el: &El, m: M, d: &mut Doc, out: &mut Out, depth: usize) -> Result<Option<Value>, String> {
    if depth > 60 {
        return Ok(None);
    }
    let values = Values::of(el);
    let m = then(values.item_transform(), m);
    let stack = ObjectStyleStack::from_styles(&d.object_styles, el.attr("AppliedObjectStyle"), true);
    let look = Look { list: std::iter::once(el).chain(stack.styles()).collect() };
    let name = values.name().filter(|n| !n.starts_with("$ID/")).unwrap_or_default().to_string();
    let mut inside: Vec<Value> = Vec::new();
    for k in items(el) {
        inside.extend(item(k, m, d, out, depth + 1)?);
    }
    let mut v;
    let kind;
    if el.local() == "Group" || el.local() == "MultiStateObject" || (el.local() == "Button" && geometry(el).is_none()) {
        if inside.is_empty() {
            return Ok(None);
        }
        v = json!({"t": "group", "kids": inside});
        kind = "Group";
    } else {
        let (path, rounded) = outline(el, &look, m);
        for g in el.elements().filter(|e| matches!(e.local(), "Image" | "EPS" | "PDF" | "ImportedPage" | "WMF" | "PICT" | "SVG")) {
            if let Some(p) = picture(g, m, d, out)? {
                inside.push(p);
            }
        }
        let fill = paint(&look, "Fill", d, el, m).filter(|_| el.local() != "GraphicLine");
        let line = stroke(&look, d, el, m);
        let base = |fill: Option<Value>, line: Option<Value>| {
            let mut s = json!({"t": "shape", "p": path, "evenodd": true});
            if let Some(f) = fill {
                set(&mut s, "fill", f);
            }
            if let Some(l) = line {
                set(&mut s, "stroke", l);
            }
            s
        };
        let words = if el.local() == "TextFrame" { frame(el, &look, m, d, out) } else { Vec::new() };
        kind = match el.local() {
            "TextFrame" => "Text frame",
            "Oval" => "Ellipse",
            "Rectangle" if rounded => "Rounded rectangle",
            "GraphicLine" => "Line",
            _ if !inside.is_empty() => "Picture frame",
            "Polygon" => "Polygon",
            _ => "Rectangle",
        };
        let mut kids = Vec::new();
        if !inside.is_empty() {
            if fill.is_some() {
                inside.insert(0, base(fill, None));
            }
            kids.push(json!({"t": "group", "kids": inside, "clip": path, "name": "Picture"}));
            if line.is_some() {
                kids.push(base(None, line));
            }
        } else if fill.is_some() || line.is_some() {
            kids.push(base(fill, line));
        }
        kids.extend(words);
        match kids.len() {
            0 => return Ok(None),
            1 => v = kids.remove(0),
            _ => v = json!({"t": "group", "kids": kids}),
        }
    }
    let mut opacity = 1.0;
    let mut blend = String::new();
    if let Some(t) = stack.merged_child(el, "TransparencySetting") {
        if let Some(b) = t.child(Local("BlendingSetting")) {
            opacity = b.attr_f64("Opacity").unwrap_or(100.0) / 100.0;
            blend = b.attr("BlendMode").unwrap_or_default().to_string();
        }
        let mut fx = Vec::new();
        if let Some(s) = t.child(Local("DropShadowSetting")).filter(|s| s.attr("Mode") == Some("Drop")) {
            let (x, y) = (s.attr_f64("XOffset").unwrap_or(0.0), s.attr_f64("YOffset").unwrap_or(0.0));
            let c = s.attr("EffectColor").and_then(|c| d.colors.get(c)).cloned().unwrap_or(json!({"gray": 0}));
            fx.push(json!({"k": "dropshadow", "c": c, "opacity": s.attr_f64("Opacity").unwrap_or(75.0) / 100.0, "size": s.attr_f64("Size").unwrap_or(5.0),
                "distance": x.hypot(y), "angle": 180.0 - y.atan2(x).to_degrees(), "spread": s.attr_f64("Spread").unwrap_or(0.0),
                "blend": s.attr("BlendMode").unwrap_or("Multiply").to_lowercase()}));
        }
        for (key, k) in [("InnerShadowSetting", "innershadow"), ("OuterGlowSetting", "outerglow"), ("InnerGlowSetting", "innerglow")] {
            if let Some(s) = t.child(Local(key)).filter(|s| s.attr("Applied") == Some("true")) {
                let c = s.attr("EffectColor").and_then(|c| d.colors.get(c)).cloned().unwrap_or(json!({"gray": if k == "innershadow" { 0 } else { 1 }}));
                fx.push(json!({"k": k, "c": c, "opacity": s.attr_f64("Opacity").unwrap_or(75.0) / 100.0, "size": s.attr_f64("Size").unwrap_or(5.0),
                    "distance": s.attr_f64("Distance").unwrap_or(5.0), "angle": s.attr_f64("Angle").unwrap_or(120.0),
                    "spread": s.attr_f64("Spread").or(s.attr_f64("ChokeAmount")).unwrap_or(0.0), "blend": s.attr("BlendMode").unwrap_or_default().to_lowercase()}));
            }
        }
        if ["FeatherSetting", "DirectionalFeatherSetting", "GradientFeatherSetting", "BevelAndEmbossSetting", "SatinSetting"]
            .iter()
            .any(|k| t.child(Local(k)).is_some_and(|s| s.attr("Applied") == Some("true") || s.attr("Mode") == Some("Standard")))
        {
            out.warn("Feather, bevel and satin effects of InDesign were left out.");
        }
        if !fx.is_empty() {
            set(&mut v, "fx", Value::Array(fx));
        }
    }
    let name = if name.is_empty() && v["t"] != "text" { kind } else { &name };
    common(&mut v, name, !values.visible(), values.locked(), opacity, &blend);
    if look.on("Nonprinting") {
        set(&mut v, "hidden", json!(true));
    }
    Ok(Some(v))
}

/// The item's outline on the page; whether its corners were rounded.
fn outline(el: &El, look: &Look, m: M) -> (Value, bool) {
    let mut to = Paths::new(m);
    let Some(g) = geometry(el) else { return (to.done(), false) };
    let p = |a: [f64; 2]| (a[0], a[1]);
    // Rounded corners belong to plain rectangles; the four corners run top left, bottom left, bottom right, top right.
    if let [s] = g.paths.as_slice()
        && !s.open
        && s.points.len() == 4
        && s.points.iter().all(|q| q.anchor == q.left && q.anchor == q.right)
    {
        let mut radii = [0.0; 4];
        for (i, corner) in ["TopLeft", "BottomLeft", "BottomRight", "TopRight"].iter().enumerate() {
            let option = look.get(&format!("{corner}CornerOption")).or_else(|| look.get("CornerOption"));
            if option.is_some_and(|o| o != "None") {
                radii[i] = look.num(&format!("{corner}CornerRadius")).or_else(|| look.num("CornerRadius")).unwrap_or(0.0).max(0.0);
            }
        }
        if radii.iter().any(|r| *r > 0.0) {
            let a: Vec<_> = s.points.iter().map(|q| p(q.anchor)).collect();
            for i in 0..4 {
                let (c, before, after) = (a[i], a[(i + 3) % 4], a[(i + 1) % 4]);
                let toward = |q: (f64, f64)| {
                    let l = (q.0 - c.0).hypot(q.1 - c.1).max(1e-9);
                    ((q.0 - c.0) / l, (q.1 - c.1) / l, l)
                };
                let (b, n) = (toward(before), toward(after));
                let r = radii[i].min(b.2 / 2.0).min(n.2 / 2.0);
                let at = |v: (f64, f64, f64), k: f64| (c.0 + v.0 * k, c.1 + v.1 * k);
                if i == 0 { to.start(at(b, r)) } else { to.line(at(b, r)) }
                if r > 0.0 {
                    to.cubic(at(b, r * 0.4477), at(n, r * 0.4477), at(n, r));
                }
            }
            let c = a[0];
            let l = (a[3].0 - c.0).hypot(a[3].1 - c.1).max(1e-9);
            let r = radii[0].min(l / 2.0).min((a[1].0 - c.0).hypot(a[1].1 - c.1) / 2.0);
            to.line((c.0 + (a[3].0 - c.0) / l * r, c.1 + (a[3].1 - c.1) / l * r));
            to.end(true);
            return (to.done(), true);
        }
    }
    for s in &g.paths {
        let Some(first) = s.points.first() else { continue };
        to.start(p(first.anchor));
        for w in s.points.windows(2) {
            to.cubic(p(w[0].right), p(w[1].left), p(w[1].anchor));
        }
        if !s.open && let Some(last) = s.points.last() {
            to.cubic(p(last.right), p(first.left), p(first.anchor));
        }
        to.end(!s.open);
    }
    (to.done(), false)
}

fn stroke(look: &Look, d: &Doc, el: &El, m: M) -> Option<Value> {
    let w = look.num("StrokeWeight").unwrap_or(0.0);
    if w <= 0.0 {
        return None;
    }
    let paint = paint(look, "Stroke", d, el, m)?;
    let kind = look.get("StrokeType").unwrap_or_default();
    let (cap, join) = (look.get("EndCap").unwrap_or_default(), look.get("EndJoin").unwrap_or_default());
    let custom = d.dashes.get(&kind).map(|s| s.1.clone()).filter(|a| !a.is_empty());
    let dash: Vec<f64> = match custom {
        Some(a) => a,
        None if kind.contains("Dotted") || kind.contains("Dots") => vec![0.001, w * 2.0],
        None if kind.contains("Dashed (4 and 4)") => vec![w * 4.0, w * 4.0],
        None if kind.contains("Dashed") => vec![w * 3.0, w * 2.0],
        None => Vec::new(),
    };
    let round = cap.starts_with("Round") || kind.contains("Dotted");
    Some(json!({
        "paint": paint, "w": w,
        "cap": if round { "round" } else if cap.starts_with("Projecting") { "square" } else { "butt" },
        "join": if join.starts_with("Round") { "round" } else if join.starts_with("Bevel") { "bevel" } else { "miter" },
        "miter": look.num("MiterLimit").unwrap_or(4.0),
        "align": match look.get("StrokeAlignment").as_deref() { Some("InsideAlignment") => "inside", Some("OutsideAlignment") => "outside", _ => "center" },
        "dash": dash,
    }))
}

fn picture(g: &El, m: M, d: &mut Doc, out: &mut Out) -> Result<Option<Value>, String> {
    let v = Values::of(g);
    let m = then(v.item_transform(), m);
    let bounds = v.prop_el("GraphicBounds").and_then(|b| Some([b.attr_f64("Left")?, b.attr_f64("Top")?, b.attr_f64("Right")?, b.attr_f64("Bottom")?]));
    let link = g.child(Local("Link")).and_then(|l| l.attr("LinkResourceURI")).map(craft_idml::value::uri_to_path).unwrap_or_default();
    let name = link.rsplit(['/', '\\', ':']).next().unwrap_or_default().to_string();
    let preview = g.attr("Self").and_then(|id| d.previews.get(id)).cloned();
    let mut n = json!({"t": "image"});
    // The picture itself, when the document holds it.
    let own = g.descendants().find(|e| e.local() == "Contents").map(|c| c.text().into_owned()).filter(|t| t.len() > 100);
    let data = own.map(|t| craft_idml::value::base64_decode(&t)).filter(|b| b.len() > 64);
    let beside = [Path::new(&link).to_path_buf(), d.folder.join(&name), d.folder.join("Links").join(&name)];
    let found = beside.iter().find(|p| !name.is_empty() && p.is_file());
    if let Some(data) = data {
        let img = out.image("file", 0, 0, &data)?;
        set(&mut n, "image", img);
    } else if let Some(p) = found {
        set(&mut n, "link", json!(p.to_string_lossy()));
    } else {
        d.missing += 1;
    }
    match preview {
        Some(p) if n.get("image").is_none() => set(&mut n, "image", p),
        Some(p) => set(&mut n, "spare", p),
        None => {}
    }
    if n.get("image").is_none() && n.get("link").is_none() {
        return Ok(None);
    }
    let [l, t, r, b] = bounds.unwrap_or([0.0, 0.0, 0.0, 0.0]);
    if r > l && b > t {
        set(&mut n, "m", json!(then([r - l, 0.0, 0.0, b - t, l, t], m)));
    } else {
        // Without its size the picture is as large as its pixels say at 72 in an inch.
        set(&mut n, "m", json!(m));
        set(&mut n, "own", json!(true));
    }
    set(&mut n, "linkname", json!(name));
    common(&mut n, &name, !v.visible(), false, 1.0, "");
    Ok(Some(n))
}

/// The type in a frame: one node for every column.
fn frame(el: &El, look: &Look, m: M, d: &Doc, out: &mut Out) -> Vec<Value> {
    let Some(id) = el.attr("ParentStory").map(str::to_string) else { return Vec::new() };
    let Some(b) = geometry(el).and_then(|g| g.bounds()) else { return Vec::new() };
    let pref = |k: &str| look.inner("TextFramePreference", k);
    let num = |k: &str| pref(k).and_then(|v| v.parse::<f64>().ok());
    // One number for all sides, or a list: top, left, bottom, right.
    let inset = look.list.iter().find_map(|e| {
        let p = Values::of(e.child(Local("TextFramePreference"))?);
        let i = p.prop_el("InsetSpacing")?;
        let list: Vec<f64> = i.elements().filter_map(|e| e.text().trim().parse().ok()).collect();
        if list.len() == 4 { Some([list[0], list[1], list[2], list[3]]) } else { i.text().trim().parse().ok().map(|v| [v; 4]) }
    });
    let [t, l, bo, r] = inset.unwrap_or([0.0; 4]);
    let columns = num("TextColumnCount").unwrap_or(1.0).clamp(1.0, 40.0) as usize;
    let gutter = num("TextColumnGutter").unwrap_or(12.0);
    let (w, h) = (b[3] - b[1] - l - r, b[2] - b[0] - t - bo);
    if w <= 0.0 || h <= 0.0 {
        return Vec::new();
    }
    let one = (w - gutter * (columns as f64 - 1.0)) / columns as f64;
    let valign = match pref("VerticalJustification").as_deref() {
        Some("CenterAlign") => "center",
        Some("BottomAlign") => "bottom",
        Some("JustifyAlign") => "justify",
        _ => "top",
    };
    let Some(story) = d.stories.get(&id) else { return Vec::new() };
    if story.descendants().any(|e| e.local() == "Table") {
        out.warn("Tables of this InDesign document came in as plain type, one line for every row.");
    }
    if story.elements().any(|p| p.descendants().any(|e| matches!(e.local(), "Rectangle" | "Oval" | "Polygon" | "Group" | "TextFrame"))) {
        out.warn("Objects anchored in the type of this InDesign document were left out.");
    }
    let whole = paras(story, d);
    if whole.iter().all(|p| p["runs"].as_array().is_none_or(|r| r.iter().all(|r| r["s"].as_str().is_none_or(str::is_empty)))) {
        return Vec::new();
    }
    let linked = |k: &str| el.attr(k).filter(|v| *v != "n" && !v.is_empty());
    let mut list = Vec::new();
    for c in 0..columns {
        let to: M = [1.0, 0.0, 0.0, 1.0, b[1] + l + c as f64 * (one + gutter), b[0] + t];
        let mut v = json!({"t": "text", "m": then(to, m), "box": [one, h], "valign": valign, "paras": whole});
        if columns > 1 || linked("NextTextFrame").is_some() || linked("PreviousTextFrame").is_some() {
            set(&mut v, "thread", json!({"story": id, "frame": el.attr("Self"), "after": linked("PreviousTextFrame"), "column": c}));
        }
        list.push(v);
    }
    list
}

/// Settings of a piece of type: its own, its character style's, the paragraph's own, the paragraph style's.
fn chain<'a>(styles: &'a HashMap<String, El>, id: Option<&str>) -> Vec<&'a El> {
    let mut list: Vec<&El> = Vec::new();
    let mut next = id.map(str::to_string);
    while let Some(el) = next.and_then(|id| styles.get(&id)) {
        if list.len() > 20 || list.iter().any(|e| std::ptr::eq(*e, el)) {
            break;
        }
        list.push(el);
        next = Values::of(el).value("BasedOn").map(|b| {
            let kind = el.local();
            if b.starts_with(kind) { b } else { format!("{kind}/{b}") }
        });
    }
    list
}

#[derive(Default)]
struct Words {
    paras: Vec<Value>,
    runs: Vec<Value>,
}

fn paras(story: &El, d: &Doc) -> Vec<Value> {
    let mut w = Words::default();
    for p in story.elements() {
        walk(p, None, &[], d, &mut w, 0);
    }
    // The story ends with its last paragraph, not with an empty one after it.
    if !w.runs.is_empty() {
        end(&mut w, &Look { list: Vec::new() });
    }
    w.paras
}

fn walk(el: &El, para: Option<&El>, chars: &[&El], d: &Doc, w: &mut Words, depth: usize) {
    if depth > 80 {
        return;
    }
    match el.local() {
        "ParagraphStyleRange" => {
            for k in el.elements() {
                walk(k, Some(el), &[], d, w, depth + 1);
            }
        }
        "CharacterStyleRange" => {
            for k in el.elements() {
                walk(k, para, &[el], d, w, depth + 1);
            }
        }
        "Content" | "Br" => {
            let mut list: Vec<&El> = Vec::new();
            for c in chars {
                list.push(c);
                list.extend(chain(&d.chars, c.attr("AppliedCharacterStyle")));
            }
            if let Some(p) = para {
                list.push(p);
                list.extend(chain(&d.para, p.attr("AppliedParagraphStyle")));
            }
            list.extend(d.para.get("ParagraphStyle/$ID/[No paragraph style]"));
            let look = Look { list };
            if el.local() == "Br" {
                if w.runs.is_empty() {
                    w.runs.push(run(String::new(), &look, d));
                }
                end(w, &look);
                return;
            }
            let mut text = String::new();
            for n in &el.children {
                match n {
                    Node::Text(t) | Node::CData(t) => text.push_str(t),
                    Node::Pi { target, data } if target == "ACE" => match data.trim() {
                        "18" => text.push_str("{page}"),
                        "8" => text.push('\t'),
                        _ => {}
                    },
                    _ => {}
                }
            }
            // Line breaks inside a paragraph, and marks that don't show.
            let text = text.replace('\u{2028}', "\u{b}").replace(['\u{feff}', '\u{fffc}', '\u{ad}'], "");
            if !text.is_empty() {
                let r = run(text, &look, d);
                w.runs.push(r);
            }
        }
        "Table" => {
            if !w.runs.is_empty() {
                end(w, &Look { list: Vec::new() });
            }
            let mut row = None;
            for c in el.children(Local("Cell")) {
                // (cells are named "column:row")
                let r = c.attr("Name").and_then(|n| n.split(':').nth(1)).map(str::to_string);
                if row.is_some() && row != r {
                    end(w, &Look { list: Vec::new() });
                }
                let mut inner = Words::default();
                for p in c.elements() {
                    walk(p, None, &[], d, &mut inner, depth + 1);
                }
                let mut runs: Vec<Value> = Vec::new();
                for p in inner.paras {
                    runs.extend(p["runs"].as_array().cloned().unwrap_or_default());
                }
                runs.extend(inner.runs);
                if row == r && row.is_some() {
                    w.runs.push(json!({"s": "\t", "size": runs.first().map_or(json!(12), |r| r["size"].clone())}));
                }
                w.runs.extend(runs);
                row = r;
            }
            if !w.runs.is_empty() {
                end(w, &Look { list: Vec::new() });
            }
        }
        "Change" if el.attr("ChangeType") == Some("DeletedText") => {}
        "XMLElement" | "HyperlinkTextSource" | "CrossReferenceSource" | "Change" | "HyperlinkTextDestination" | "ParagraphDestination" => {
            for k in el.elements() {
                walk(k, para, chars, d, w, depth + 1);
            }
        }
        "TextVariableInstance" => {
            if let Some(t) = el.attr("ResultText") {
                let content = El::new("Content").with_text(t.replace("$ID/", ""));
                walk(&content, para, chars, d, w, depth + 1);
            }
        }
        _ => {}
    }
}

fn end(w: &mut Words, look: &Look) {
    let align = match look.get("Justification").as_deref() {
        Some("CenterAlign") => "center",
        Some("RightAlign") | Some("AwayFromBindingSide") => "right",
        Some("LeftJustified") => "justify",
        Some("CenterJustified") => "justifycenter",
        Some("RightJustified") => "justifyright",
        Some("FullyJustified") => "justifyall",
        _ => "left",
    };
    let num = |k: &str| look.num(k).unwrap_or(0.0);
    let list = match look.get("BulletsAndNumberingListType").as_deref() {
        Some("BulletList") => 1,
        Some("NumberedList") => 2,
        _ => 0,
    };
    let runs = std::mem::take(&mut w.runs);
    w.paras.push(json!({"align": align, "left": num("LeftIndent"), "right": num("RightIndent"), "first": num("FirstLineIndent"), "before": num("SpaceBefore"),
        "after": num("SpaceAfter"), "hyphens": look.on("Hyphenation"), "list": list, "runs": runs}));
}

fn run(text: String, look: &Look, d: &Doc) -> Value {
    let size = look.num("PointSize").unwrap_or(12.0);
    let tint = look.num("FillTint").unwrap_or(-1.0);
    let fill = look.get("FillColor").and_then(|id| d.colors.get(&id)).map_or(json!({"gray": 0}), |c| tinted(c, tint));
    let caps = look.get("Capitalization").unwrap_or_default();
    let mut v = json!({"s": text, "size": size, "fill": fill, "family": look.get("AppliedFont").unwrap_or_default(), "style": look.get("FontStyle").unwrap_or("Regular".into()),
        "track": look.num("Tracking").unwrap_or(0.0), "hs": look.num("HorizontalScale").unwrap_or(100.0), "vs": look.num("VerticalScale").unwrap_or(100.0),
        "rise": look.num("BaselineShift").unwrap_or(0.0), "caps": caps == "AllCaps" || caps == "CapToSmallCap", "small": caps == "SmallCaps",
        "under": look.on("Underline"), "strike": look.on("StrikeThru")});
    match look.get("Position").as_deref() {
        Some("Superscript") => set(&mut v, "pos", json!("super")),
        Some("Subscript") => set(&mut v, "pos", json!("sub")),
        _ => {}
    }
    match look.num("Leading") {
        Some(l) => set(&mut v, "lead", json!(l)),
        None => {
            let auto = look.num("AutoLeading").unwrap_or(120.0);
            if (auto - 120.0).abs() > 0.1 {
                set(&mut v, "lead", json!(size * auto / 100.0));
            }
        }
    }
    v
}

