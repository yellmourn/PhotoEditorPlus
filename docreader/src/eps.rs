//! EPS and PostScript: drawn into a PDF, which the editor opens like any other.

use std::path::Path;

pub fn read(bytes: &[u8], folder: &Path) -> Result<(), String> {
    let bytes = &from_start(bytes)[..];
    let done = craft_ps::read::eps_to_pdf(bytes, craft_ps::read::Limits { fallback_font: Some(crate::fonts::stand_in), ..Default::default() }).map_err(|e| format!("This EPS file could not be drawn ({e})."))?;
    std::fs::write(folder.join("drawing.pdf"), &done.pdf).map_err(|e| e.to_string())?;
    let notes: Vec<String> = done.warnings.iter().map(|w| w.to_string()).collect();
    std::fs::write(folder.join("warnings.txt"), notes.join("\n")).map_err(|e| e.to_string())
}

/// Printer drivers put commands for the printer in front, and some programs forget the first line.
fn from_start(bytes: &[u8]) -> std::borrow::Cow<'_, [u8]> {
    let head = &bytes[..bytes.len().min(16384)];
    if !bytes.starts_with(&[0xC5, 0xD0, 0xD3, 0xC6]) && !bytes.starts_with(b"%!") {
        if let Some(at) = head.windows(4).position(|w| w == b"%!PS") {
            return bytes[at..].into();
        }
        if head.windows(14).any(|w| w == b"%%BoundingBox:") {
            return [b"%!PS-Adobe-3.0 EPSF-3.0\n", bytes].concat().into();
        }
    }
    bytes.into()
}

/// EPS files for Windows carry a small TIFF or WMF picture next to the PostScript.
pub fn preview(bytes: &[u8]) -> Option<(bool, Vec<u8>)> {
    if !bytes.starts_with(&[0xC5, 0xD0, 0xD3, 0xC6]) {
        return None;
    }
    let n = |at: usize| Some(u32::from_le_bytes(bytes.get(at..at + 4)?.try_into().ok()?) as usize);
    for (at, tiff) in [(20, true), (12, false)] {
        let (from, size) = (n(at)?, n(at + 4)?);
        if size > 0 {
            return Some((tiff, bytes.get(from..from.checked_add(size)?)?.to_vec()));
        }
    }
    None
}
