//! pepdocs: turns InDesign, Affinity, CorelDRAW, EPS and USD files into something PhotoEditorPlus reads itself.
//!
//!   pepdocs read <file> <empty folder>     writes drawing.json (pages of shapes, type and pictures) and picture files,
//!                                          or drawing.pdf (EPS), or scene.json + scene.bin (USD)
//!   pepdocs preview <file> <folder>        writes the small picture kept inside the file, if there is one: prints its name
//!
//! Exit code 0 = done, 1 = the reason stands in the error output, in words for people. What drawing.json holds is
//! described in out.rs; src/formats/DocReader.cpp is the other end. It only reads the file named (and pictures or
//! layers next to it that the file refers to) and only writes into the folder.

mod affinity;
mod cdr;
mod eps;
mod fonts;
mod idml;
mod out;
mod scene;

use std::path::Path;
use std::process::ExitCode;

type Result<T> = std::result::Result<T, String>;

enum Kind {
    Affinity,
    Cdr,
    Cmx,
    Indd,
    Idml,
    Eps,
    Usd,
}

/// What the file is, by its content; the name only decides between things that look alike.
fn kind_of(bytes: &[u8], path: &Path) -> Option<Kind> {
    let suffix = path.extension().map(|e| e.to_string_lossy().to_lowercase()).unwrap_or_default();
    if craft_affinity::is_affinity(bytes) {
        return Some(Kind::Affinity);
    }
    if craft_cdr::is_cmx(bytes) {
        return Some(Kind::Cmx);
    }
    if craft_cdr::is_cdr(bytes) {
        return Some(Kind::Cdr);
    }
    if indd::Header::parse(&bytes[..bytes.len().min(indd::header::PROBE_LEN)]).is_ok() {
        return Some(Kind::Indd);
    }
    match suffix.as_str() {
        "usd" | "usda" | "usdc" | "usdz" => Some(Kind::Usd),
        _ if bytes.starts_with(b"PXR-USDC") || bytes.starts_with(b"#usda") => Some(Kind::Usd),
        "idml" | "idms" => Some(Kind::Idml),
        "eps" | "epsf" | "ps" | "epsi" => Some(Kind::Eps),
        _ if bytes.starts_with(b"%!PS") || bytes.starts_with(&[0xC5, 0xD0, 0xD3, 0xC6]) => Some(Kind::Eps),
        _ => None,
    }
}

fn read(path: &Path, folder: &Path) -> Result<()> {
    let bytes = std::fs::read(path).map_err(|e| format!("The file could not be opened: {e}."))?;
    let kind = kind_of(&bytes, path).ok_or("This is not a file of the kind its name says, or it is damaged.")?;
    let mut out = out::Out::new(folder);
    match kind {
        Kind::Affinity => affinity::read(&bytes, &mut out),
        Kind::Cdr => cdr::read(&bytes, false, &mut out),
        Kind::Cmx => cdr::read(&bytes, true, &mut out),
        Kind::Indd => idml::read_indd(&bytes, path, &mut out),
        Kind::Idml => idml::read_idml(&bytes, path, &mut out),
        Kind::Eps => eps::read(&bytes, folder),
        Kind::Usd => scene::read(&bytes, path, folder),
    }
}

fn preview(path: &Path, folder: &Path) -> Result<String> {
    let bytes = std::fs::read(path).map_err(|e| format!("The file could not be opened: {e}."))?;
    let none = || "There is no preview in this file.".to_string();
    let (name, data) = match kind_of(&bytes, path).ok_or_else(none)? {
        Kind::Affinity => ("preview.png", craft_affinity::preview(&bytes).map_err(|e| e.to_string())?.png.to_vec()),
        Kind::Cdr => {
            let p = craft_cdr::preview(&bytes, craft_cdr::Limits::default()).map_err(|e| e.to_string())?.ok_or_else(none)?;
            let name = if matches!(p.format, craft_cdr::PreviewFormat::Bmp) { "preview.bmp" } else { "preview.png" };
            (name, p.bytes.into_owned())
        }
        Kind::Indd => ("preview.jpg", idml::indd_preview(&bytes).ok_or_else(none)?),
        Kind::Eps => {
            let (tiff, data) = eps::preview(&bytes).ok_or_else(none)?;
            (if tiff { "preview.tif" } else { "preview.wmf" }, data)
        }
        _ => return Err(none()),
    };
    std::fs::write(folder.join(name), data).map_err(|e| e.to_string())?;
    Ok(name.into())
}

fn work() -> Result<()> {
    let args: Vec<_> = std::env::args_os().collect();
    if args.len() != 4 {
        return Err("usage: pepdocs read|preview <file> <folder>".into());
    }
    let (path, folder) = (Path::new(&args[2]), Path::new(&args[3]));
    match args[1].to_str() {
        Some("read") => read(path, folder),
        Some("preview") => preview(path, folder).map(|name| println!("{name}")),
        _ => Err("usage: pepdocs read|preview <file> <folder>".into()),
    }
}

fn main() -> ExitCode {
    // Deeply nested files need more room than a program starts with.
    let done = std::thread::Builder::new().stack_size(256 << 20).spawn(work).map(|t| t.join());
    match done {
        Ok(Ok(Ok(()))) => ExitCode::SUCCESS,
        Ok(Ok(Err(why))) => {
            eprintln!("{why}");
            ExitCode::FAILURE
        }
        _ => {
            eprintln!("The file is damaged in a way that stopped the reader.");
            ExitCode::FAILURE
        }
    }
}
