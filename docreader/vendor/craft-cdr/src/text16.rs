//! PhotoEditorPlus: the text of versions 16 (X6) and later. Its `txsm` chunk holds, for every
//! paragraph, the looks of its characters as JSON and the characters themselves; where the fields
//! lie was learned from libcdr (CDRParser::readTxsm16 and _readX6StyleString).

use crate::bytes::Rd;
use crate::model::{Align, Color, Paragraph, Run};
use serde_json::Value;
use std::collections::HashMap;
use std::sync::Arc;

pub(crate) struct Text16 {
    pub(crate) paragraphs: Vec<Paragraph>,
    pub(crate) on_path: bool,
    /// Paragraphs and characters.
    pub(crate) taken: usize,
}

#[derive(Clone, Debug, Default, PartialEq)]
struct Look {
    font: Option<Arc<str>>,
    size: Option<f64>,
    weight: Option<u16>,
    italic: Option<bool>,
    /// `Some(None)`: no fill.
    fill: Option<Option<Color>>,
    charset: u16,
    align: Option<u64>,
}

pub(crate) fn read(b: &[u8], version: u16, left: usize, fill: Option<&Color>) -> Option<Text16> {
    let mut r = Rd::new(b);
    let framed = r.u32()? != 0;
    r.skip(37)?;
    let frames = r.u32()?;
    let mut on_path = false;
    for _ in 0..frames {
        r.skip(4 + 48)?;
        if r.u32()? == 1 {
            on_path = true;
            r.skip(12 * 4)?;
        } else {
            r.skip(8)?;
        }
        if !framed {
            r.skip(16)?;
            let n = r.u32()? as usize;
            r.skip(if version > 1600 { n } else { n.checked_mul(2)? })?;
        }
    }
    let count = r.u32()? as usize;
    let mut out = Text16 { paragraphs: Vec::new(), on_path, taken: 0 };
    let mut known: HashMap<Vec<u8>, Value> = HashMap::new();
    for _ in 0..count {
        r.skip(4 + 1 + usize::from(framed))?;
        let mut base = Look::default();
        style(&mut r, version, &mut known, &mut base)?;
        let records = r.u32()? as usize;
        let mut looks = Vec::new();
        for _ in 0..records {
            r.skip(2)?;
            let (own, more) = (r.u16()?, r.u16()?);
            if more & 4 != 0 {
                let n = r.u32()? as usize;
                r.skip(n.checked_mul(2)?)?;
            }
            let mut look = base.clone();
            if own != 0 || more & 4 != 0 {
                style(&mut r, version, &mut known, &mut look)?;
            }
            looks.push(look);
        }
        let chars = r.u32()? as usize;
        out.taken = out.taken.checked_add(chars)?.checked_add(1)?;
        if out.taken > left || chars.checked_mul(8)? > r.left() {
            return None;
        }
        let places: Vec<u32> = (0..chars).map(|_| r.u32().and_then(|v| r.skip(4).map(|()| v))).collect::<Option<_>>()?;
        let bytes = r.u32()? as usize;
        let mut t = Rd::new(r.bytes(bytes)?);
        r.skip(1)?;
        if on_path {
            // (each character's place on the path)
            r.skip(chars.checked_mul(24)?.min(r.left()))?;
        }
        let mut runs: Vec<(usize, Vec<u16>)> = Vec::new();
        for (i, place) in places.iter().enumerate() {
            let at = ((place >> 17) & 0x7f) as usize;
            let look = looks.get(at).unwrap_or(&base);
            let units = if place & 1 != 0 {
                vec![t.u16()?]
            } else {
                crate::text::byte_char(look.charset, t.u8()?).encode_utf16(&mut [0; 2]).to_vec()
            };
            if units == [0x0d] && (i == 0 || i + 1 == places.len()) {
                continue;
            }
            let units = if units == [0x0d] { vec![0x0a] } else { units };
            match runs.last_mut() {
                Some((last, text)) if *last == at => text.extend(units),
                _ => runs.push((at, units)),
            }
        }
        let align = looks.first().and_then(|l| l.align).or(base.align);
        out.paragraphs.push(Paragraph {
            align: match align {
                Some(1) => Align::Left,
                Some(2) => Align::Center,
                Some(3) => Align::Right,
                Some(4) => Align::Justify,
                Some(5) => Align::ForceJustify,
                _ => Align::None,
            },
            runs: runs
                .into_iter()
                .map(|(at, text)| {
                    let look = looks.get(at).unwrap_or(&base);
                    Run {
                        text: String::from_utf16_lossy(&text),
                        font: look.font.clone(),
                        size: look.size,
                        weight: look.weight.unwrap_or(400),
                        italic: look.italic.unwrap_or(false),
                        fill: look.fill.clone().unwrap_or_else(|| fill.cloned()),
                        outline: None,
                    }
                })
                .collect(),
        });
    }
    Some(out)
}

/// What the style at `r` says over `look`: a length, then JSON in UTF-16 (version 16) or UTF-8.
fn style(r: &mut Rd, version: u16, known: &mut HashMap<Vec<u8>, Value>, look: &mut Look) -> Option<()> {
    let n = r.u32()? as usize;
    let raw = r.bytes(if version < 1700 { n.checked_mul(2)? } else { n })?;
    let json = known.entry(raw.to_vec()).or_insert_with(|| {
        let text = if version < 1700 {
            String::from_utf16_lossy(&raw.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect::<Vec<_>>())
        } else {
            String::from_utf8_lossy(raw).into_owned()
        };
        serde_json::from_str(text.trim_end_matches('\0')).unwrap_or(Value::Null)
    });
    // Numbers stand in quotes or not.
    let number = |v: &Value| v.as_f64().or_else(|| v.as_str().and_then(|s| s.trim().parse().ok()));
    let latin = &json["character"]["latin"];
    if let Some(name) = latin["font"].as_str().filter(|n| !n.is_empty()) {
        look.font = Some(name.into());
    }
    if let Some(v) = number(&latin["charset"]) {
        look.charset = v as u16;
    }
    if let Some(v) = number(&latin["size"]).filter(|v| *v > 0.0) {
        look.size = Some(v * 72.0 / 254_000.0);
    }
    if let Some(v) = number(&latin["weight"]) {
        look.weight = Some(crate::text::weight(v as u32).0);
    }
    if let Some(v) = number(&latin["italic"]) {
        look.italic = Some(v != 0.0);
    }
    let fill = &json["character"]["fill"];
    let color = fill["primaryColor"].as_str().and_then(color);
    match number(&fill["type"]) {
        Some(0.0) => look.fill = Some(None),
        _ if color.is_some() => look.fill = Some(color),
        _ => {}
    }
    if let Some(v) = number(&json["paragraph"]["justify"]) {
        look.align = Some(v as u64);
    }
    Some(())
}

/// "CMYK,USER,0,100,100,0,100,00000000-0000-0000-0000-000000000000": the model, the palette, the
/// values, the tint in percent and an id. Spot colors carry a stand-in after "~,".
fn color(s: &str) -> Option<Color> {
    let parts: Vec<&str> = s.split(',').map(str::trim).collect();
    let v: Vec<f32> = parts.iter().skip(2).map_while(|p| p.parse::<u32>().ok()).map(|n| n as f32).collect();
    let share = |n: f32, of: f32| (n / of).clamp(0.0, 1.0);
    match (*parts.first()?, v.as_slice()) {
        ("CMYK" | "CMYK100", [c, m, y, k, ..]) => Some(Color::Cmyk([*c, *m, *y, *k].map(|n| share(n, 100.0)))),
        ("CMYK255", [c, m, y, k, ..]) => Some(Color::Cmyk([*c, *m, *y, *k].map(|n| share(n, 255.0)))),
        ("RGB255", [r, g, b, ..]) => Some(Color::Rgb([*r, *g, *b].map(|n| share(n, 255.0)))),
        ("GRAY255", [g, ..]) => Some(Color::Gray(1.0 - share(*g, 255.0))),
        ("REGCOLOR", _) => Some(Color::Registration),
        _ => {
            let rest = s.split_once(",~,")?.1;
            let at = ["CMYK", "RGB255", "GRAY255"].iter().filter_map(|m| rest.find(m)).min()?;
            color(rest.get(at..)?.split(",~,").next()?)
        }
    }
}
