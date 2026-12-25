//! What the helper hands to the editor.
//!
//! drawing.json: { "unit": units in an inch, "warnings": [...], "cmyk": profile file, "facing": bool, "cover": bool,
//!                 "pixels": a unit is a pixel (else the editor picks the resolution),
//!                 "pages": [ { "name", "w", "h", "paper": white background, "guides": [["h"|"v", place]], "nodes": [...] } ] }
//! Everything lies in units, y pointing down, the page's top left corner at (0, 0). Lists of nodes start at the bottom.
//! Node, "t" is one of
//!   group: "kids", "board": [x, y, w, h] with "fill" (an artboard)
//!   shape: "p" (path), "evenodd", "fill" (paint), "stroke": {"paint", "w", "cap", "join", "miter", "align", "dash", "phase"},
//!          "tile": {"image", "m"} (a picture that repeats)
//!   text:  "m" (text space to page), "box": [w, h] (else type at a point, its first baseline at 0), "inset": [l, t, r, b],
//!          "valign": top|center|bottom|justify, "paras": [{"align", "left", "right", "first", "before", "after", "runs": [{"s",
//!          "family", "style", "ps", "weight", "italic", "size", "track", "hs", "vs", "lead", "rise", "fill", "caps", "small",
//!          "under", "strike", "pos"}]}], "thread": [story, place in it] (type that runs on in the next frame: only the first has "paras")
//!   image: "image", "m" (the picture as a 1 x 1 square to page), "link" and "linkname" when the picture is a file of its own
//! and any of "name", "hidden", "locked", "opacity" 0..1, "blend", "clip" (path), "mask": {"image", "m"}, "fx": [...].
//! Path: [{"c": closed, "p": [x, y, then x1, y1, x2, y2, x, y for every curve]}]. Matrix: [a, b, c, d, e, f].
//! Paint: {"c": color} or {"g": {"kind": linear|radial|conical, "stops": [{"o", "c", "mid"}], "m": 0..1 space to page}}.
//! Color: {"rgb"|"cmyk"|"lab"|"gray": numbers 0..1 (Lab as usual, gray 1 = white), "a"}.
//! Image: {"src": file, "kind": file|rgba|rgb|cmyk|cmyka|gray|lab, "w", "h", "alpha": file with one byte per pixel}.

use serde_json::{Map, Value, json};
use std::path::{Path, PathBuf};

pub struct Out {
    folder: PathBuf,
    files: usize,
    warnings: Vec<String>,
    pub pages: Vec<Value>,
    pub top: Map<String, Value>,
}

impl Out {
    pub fn new(folder: &Path) -> Out {
        Out { folder: folder.into(), files: 0, warnings: Vec::new(), pages: Vec::new(), top: Map::new() }
    }

    pub fn warn(&mut self, text: impl Into<String>) {
        let text = text.into();
        if !text.is_empty() && !self.warnings.contains(&text) && self.warnings.len() < 200 {
            self.warnings.push(text);
        }
    }

    /// Writes a file beside drawing.json and gives its name.
    pub fn file(&mut self, data: &[u8], suffix: &str) -> Result<String, String> {
        self.files += 1;
        let name = format!("f{}.{suffix}", self.files);
        std::fs::write(self.folder.join(&name), data).map_err(|e| format!("There is no room to unpack this file: {e}."))?;
        Ok(name)
    }

    pub fn image(&mut self, kind: &str, w: u32, h: u32, data: &[u8]) -> Result<Value, String> {
        let src = self.file(data, "bin")?;
        Ok(json!({"src": src, "kind": kind, "w": w, "h": h}))
    }

    pub fn finish(&mut self, unit: f64) -> Result<(), String> {
        let this = self;
        let mut top = std::mem::take(&mut this.top);
        top.insert("unit".into(), json!(unit));
        top.insert("warnings".into(), json!(this.warnings));
        top.insert("pages".into(), Value::Array(std::mem::take(&mut this.pages)));
        let text = serde_json::to_vec(&Value::Object(top)).map_err(|e| e.to_string())?;
        std::fs::write(this.folder.join("drawing.json"), text).map_err(|e| format!("There is no room to unpack this file: {e}."))
    }
}

pub type M = [f64; 6];
pub const ID: M = [1.0, 0.0, 0.0, 1.0, 0.0, 0.0];

/// First `a`, then `b`.
pub fn then(a: M, b: M) -> M {
    [
        b[0] * a[0] + b[2] * a[1],
        b[1] * a[0] + b[3] * a[1],
        b[0] * a[2] + b[2] * a[3],
        b[1] * a[2] + b[3] * a[3],
        b[0] * a[4] + b[2] * a[5] + b[4],
        b[1] * a[4] + b[3] * a[5] + b[5],
    ]
}

pub fn map(m: M, x: f64, y: f64) -> (f64, f64) {
    (m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5])
}

/// How much a matrix enlarges, on average.
pub fn scale_of(m: M) -> f64 {
    (m[0] * m[3] - m[1] * m[2]).abs().sqrt()
}

/// Builds a path while mapping every point.
pub struct Paths {
    m: M,
    list: Vec<Value>,
    now: Vec<f64>,
    last: (f64, f64),
}

impl Paths {
    pub fn new(m: M) -> Paths {
        Paths { m, list: Vec::new(), now: Vec::new(), last: (0.0, 0.0) }
    }
    fn put(&mut self, p: (f64, f64)) {
        let (x, y) = map(self.m, p.0, p.1);
        self.now.push(round(x));
        self.now.push(round(y));
        self.last = p;
    }
    pub fn start(&mut self, p: (f64, f64)) {
        self.now.clear();
        self.put(p);
    }
    pub fn cubic(&mut self, a: (f64, f64), b: (f64, f64), p: (f64, f64)) {
        self.put(a);
        self.put(b);
        self.put(p);
    }
    pub fn line(&mut self, p: (f64, f64)) {
        let l = self.last;
        self.cubic(l, p, p);
    }
    pub fn end(&mut self, closed: bool) {
        if self.now.len() >= 8 {
            self.list.push(json!({"c": closed, "p": self.now}));
        }
        self.now.clear();
    }
    pub fn rect(&mut self, x: f64, y: f64, w: f64, h: f64) {
        self.start((x, y));
        self.line((x + w, y));
        self.line((x + w, y + h));
        self.line((x, y + h));
        self.line((x, y));
        self.end(true);
    }
    pub fn done(self) -> Value {
        Value::Array(self.list)
    }
}

pub fn round(v: f64) -> f64 {
    if v.is_finite() { (v * 1e5).round() / 1e5 } else { 0.0 }
}

/// Puts a node's own things in, leaving out what is as usual.
pub fn common(node: &mut Value, name: &str, hidden: bool, locked: bool, opacity: f64, blend: &str) {
    let Some(o) = node.as_object_mut() else { return };
    if !name.is_empty() {
        o.insert("name".into(), json!(name));
    }
    if hidden {
        o.insert("hidden".into(), json!(true));
    }
    if locked {
        o.insert("locked".into(), json!(true));
    }
    if opacity < 0.9999 {
        o.insert("opacity".into(), json!(opacity.clamp(0.0, 1.0)));
    }
    let blend = blend.to_lowercase();
    if !blend.is_empty() && blend != "normal" {
        o.insert("blend".into(), json!(blend));
    }
}

pub fn set(node: &mut Value, key: &str, v: Value) {
    if let Some(o) = node.as_object_mut() {
        o.insert(key.into(), v);
    }
}
