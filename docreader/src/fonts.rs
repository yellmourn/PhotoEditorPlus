//! The fonts of this computer, for EPS files that name a font without carrying it.

use std::collections::HashMap;
use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::sync::{Mutex, OnceLock};

/// The font for PostScript name `name`, or one that looks like it. Loaded once and kept: the reader wants it for good.
pub fn stand_in(name: &[u8]) -> Option<&'static [u8]> {
    static LOADED: OnceLock<Mutex<HashMap<PathBuf, Option<&'static [u8]>>>> = OnceLock::new();
    let name = String::from_utf8_lossy(name).to_lowercase();
    let known = index();
    let path = known.get(&name).or_else(|| similar(&name).into_iter().find_map(|n| known.get(n)))?;
    let mut loaded = LOADED.get_or_init(Default::default).lock().ok()?;
    if loaded.len() > 200 && !loaded.contains_key(path) {
        return None;
    }
    *loaded.entry(path.clone()).or_insert_with(|| std::fs::read(path).ok().map(|b| &*b.leak()))
}

/// Fonts that look like `name`, the best first.
fn similar(name: &str) -> [&'static str; 2] {
    let has = |words: &[&str]| words.iter().any(|w| name.contains(w));
    let style = usize::from(has(&["bold", "black", "heavy", "demi"])) + 2 * usize::from(has(&["italic", "oblique"]));
    const SANS: [[&str; 2]; 4] = [
        ["arialmt", "liberationsans"],
        ["arial-boldmt", "liberationsans-bold"],
        ["arial-italicmt", "liberationsans-italic"],
        ["arial-bolditalicmt", "liberationsans-bolditalic"],
    ];
    const NARROW: [[&str; 2]; 4] = [
        ["arialnarrow", "liberationsansnarrow"],
        ["arialnarrow-bold", "liberationsansnarrow-bold"],
        ["arialnarrow-italic", "liberationsansnarrow-italic"],
        ["arialnarrow-bolditalic", "liberationsansnarrow-bolditalic"],
    ];
    const SERIF: [[&str; 2]; 4] = [
        ["timesnewromanpsmt", "liberationserif"],
        ["timesnewromanps-boldmt", "liberationserif-bold"],
        ["timesnewromanps-italicmt", "liberationserif-italic"],
        ["timesnewromanps-bolditalicmt", "liberationserif-bolditalic"],
    ];
    const MONO: [[&str; 2]; 4] = [
        ["couriernewpsmt", "liberationmono"],
        ["couriernewps-boldmt", "liberationmono-bold"],
        ["couriernewps-italicmt", "liberationmono-italic"],
        ["couriernewps-bolditalicmt", "liberationmono-bolditalic"],
    ];
    if name.starts_with("symbol") {
        return ["symbolmt", "symbol"];
    }
    if has(&["dingbat"]) {
        return ["wingdings-regular", "zapfdingbats"];
    }
    let narrow = has(&["narrow", "condensed"]);
    if narrow && index().contains_key(NARROW[style][0]) || narrow && index().contains_key(NARROW[style][1]) {
        return NARROW[style];
    }
    if has(&["courier", "mono", "typewriter", "consolas"]) {
        MONO[style]
    } else if has(&["times", "roman", "serif", "palatino", "bookman", "schoolbook", "century", "garamond", "georgia", "minion", "cmr", "chancery"]) && !has(&["sans"]) {
        SERIF[style]
    } else {
        SANS[style]
    }
}

/// PostScript names (in lower case) and where their TrueType files are.
fn index() -> &'static HashMap<String, PathBuf> {
    static INDEX: OnceLock<HashMap<String, PathBuf>> = OnceLock::new();
    INDEX.get_or_init(|| {
        let mut folders = Vec::new();
        let var = |v: &str| std::env::var_os(v).map(PathBuf::from);
        if cfg!(windows) {
            folders.extend(var("WINDIR").map(|p| p.join("Fonts")));
            folders.extend(var("LOCALAPPDATA").map(|p| p.join("Microsoft").join("Windows").join("Fonts")));
        } else {
            folders.push("/usr/share/fonts".into());
            folders.extend(var("HOME").map(|p| p.join(".fonts")));
        }
        let mut found = HashMap::new();
        let mut seen = 0;
        while let Some(folder) = folders.pop() {
            for e in std::fs::read_dir(folder).into_iter().flatten().flatten() {
                let path = e.path();
                if e.file_type().is_ok_and(|t| t.is_dir()) {
                    folders.push(path);
                } else if path.extension().is_some_and(|x| x.eq_ignore_ascii_case("ttf")) {
                    if let Some(name) = postscript_name(&path) {
                        found.entry(name.to_lowercase()).or_insert(path);
                    }
                }
                seen += 1;
                if seen > 20_000 {
                    return found;
                }
            }
        }
        found
    })
}

/// Reads only the name table, so that hundreds of fonts are looked through quickly.
fn postscript_name(path: &Path) -> Option<String> {
    let mut f = File::open(path).ok()?;
    let mut head = [0u8; 12];
    f.read_exact(&mut head).ok()?;
    if head[..4] != [0, 1, 0, 0] && &head[..4] != b"true" {
        return None;
    }
    let mut tables = vec![0u8; 16 * usize::from(u16::from_be_bytes([head[4], head[5]]))];
    f.read_exact(&mut tables).ok()?;
    let n = |b: &[u8]| u32::from_be_bytes([b[0], b[1], b[2], b[3]]);
    let t = tables.chunks_exact(16).find(|t| &t[..4] == b"name")?;
    let len = n(&t[12..]).min(1 << 20) as usize;
    f.seek(SeekFrom::Start(n(&t[8..]).into())).ok()?;
    let mut b = vec![0u8; len];
    f.read_exact(&mut b).ok()?;
    let word = |at: usize| Some(usize::from(u16::from_be_bytes([*b.get(at)?, *b.get(at + 1)?])));
    let text = word(4)?;
    for i in 0..word(2)? {
        let r = 6 + 12 * i;
        if word(r + 6)? != 6 {
            continue;
        }
        let from = text + word(r + 10)?;
        let raw = b.get(from..from + word(r + 8)?)?;
        let name: String = if word(r)? == 1 { raw.iter().map(|c| char::from(*c)).collect() } else { raw.chunks_exact(2).map(|c| char::from(c[1])).collect() };
        if !name.is_empty() {
            return Some(name);
        }
    }
    None
}
