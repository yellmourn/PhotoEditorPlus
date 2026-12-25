//! USD models (.usd, .usda, .usdc, .usdz): the surfaces of the whole scene as scene.json + scene.bin.
//!
//! scene.json: { "up": "Y"|"Z", "meters": size of a unit, "notes": [...],
//!               "materials": [ { "name", "color": [r, g, b], "glow": [...], "rough", "metal", "maps": { "color"|"roughness"|
//!                 "metal"|"glow"|"normal": { "file" (in the folder) | "path" (on this computer), "channel" 0..3 } } } ],
//!               "parts": [ { "name", "m": 16 numbers row by row, "points", "counts", "corners", "uvs", "normals", "faces",
//!                 "material", "angle" } ] }
//! The lists of a part are [first, how many] numbers in scene.bin, 4 bytes each: points (3 floats), counts (corners of every
//! face), corners (points), uvs and normals (2 and 3 floats a corner), faces (material of every face). Colors are linear.
//! src/model/UsdFile.cpp is the other end.

use craft_usd::scene::{Layer, Prop, Specifier, Val, read_layer};
use craft_zip::lenient::{self, ZipArchive};
use serde_json::{Map, Value, json};
use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::rc::Rc;

/// Column vectors, row by row.
type M4 = [[f64; 4]; 4];
const ONE: M4 = [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0], [0.0, 0.0, 0.0, 1.0]];

const MAX_CORNERS: usize = 90_000_000;
const MAX_OPINIONS: usize = 4_000_000;

fn mul(a: &M4, b: &M4) -> M4 {
    std::array::from_fn(|r| std::array::from_fn(|c| (0..4).map(|k| a[r][k] * b[k][c]).sum()))
}

fn inverse(m: &M4) -> Option<M4> {
    let (mut a, mut b) = (*m, ONE);
    for i in 0..4 {
        let p = (i..4).max_by(|x, y| a[*x][i].abs().total_cmp(&a[*y][i].abs()))?;
        if a[p][i].abs() < 1e-300 {
            return None;
        }
        a.swap(i, p);
        b.swap(i, p);
        let d = a[i][i];
        for c in 0..4 {
            a[i][c] /= d;
            b[i][c] /= d;
        }
        for r in 0..4 {
            if r != i {
                let f = a[r][i];
                for c in 0..4 {
                    a[r][c] -= f * a[i][c];
                    b[r][c] -= f * b[i][c];
                }
            }
        }
    }
    Some(b)
}

/// Where a layer came from: a file on this computer, or an entry of a .usdz.
#[derive(Clone, PartialEq, Eq, Hash)]
enum Place {
    Disk(PathBuf),
    Inside(PathBuf, String),
}

struct Loaded {
    layer: Layer,
    place: Place,
    paths: HashMap<String, usize>,
}

/// Where a prim is described: its place in a layer, and how the names there become names of the whole scene.
#[derive(Clone)]
struct Opinion {
    /// The layer and its sublayers.
    stack: Rc<Vec<usize>>,
    layer: usize,
    prim: usize,
    from: Rc<str>,
    to: Rc<str>,
}

type Opinions = Rc<Vec<Opinion>>;

struct Scene<'a> {
    folder: &'a Path,
    layers: Vec<Loaded>,
    known: HashMap<Place, Option<usize>>,
    stacks: HashMap<usize, Rc<Vec<usize>>>,
    zips: HashMap<PathBuf, Option<Rc<(Vec<u8>, ZipArchive)>>>,
    root: Opinions,
    prims: HashMap<String, Opinions>,
    opinions: usize,
    notes: Vec<String>,
    materials: Vec<Value>,
    material_of: HashMap<String, (usize, String)>,
    pictures: HashMap<Place, Value>,
    parts: Vec<Value>,
    bin: Vec<u8>,
    corners: usize,
    files: usize,
    missing: usize,
}

pub fn read(bytes: &[u8], path: &Path, folder: &Path) -> Result<(), String> {
    let mut s = Scene {
        folder,
        layers: Vec::new(),
        known: HashMap::new(),
        stacks: HashMap::new(),
        zips: HashMap::new(),
        root: Rc::new(Vec::new()),
        prims: HashMap::new(),
        opinions: 0,
        notes: Vec::new(),
        materials: Vec::new(),
        material_of: HashMap::new(),
        pictures: HashMap::new(),
        parts: Vec::new(),
        bin: Vec::new(),
        corners: 0,
        files: 0,
        missing: 0,
    };
    let place = if lenient::looks_like_zip(bytes) {
        let zip = lenient::parse(bytes, 65_536).map_err(|e| format!("This .usdz file could not be read ({e})."))?;
        let first = zip.entries.iter().find(|e| is_usd(&e.name)).map(|e| e.name.clone()).ok_or("There is no model in this .usdz file.")?;
        s.zips.insert(path.into(), Some(Rc::new((bytes.to_vec(), zip))));
        Place::Inside(path.into(), first)
    } else {
        Place::Disk(path.into())
    };
    let data = s.bytes(&place).ok_or("The model in this file could not be unpacked.")?;
    let layer = read_layer(&data).map_err(|e| format!("This USD file could not be read ({e})."))?;
    drop(data);
    let first = s.add(place, layer);
    let stack = s.stack(first);
    let (mut up, mut meters) = (None, None);
    for &l in stack.iter() {
        up = up.or(s.layers[l].layer.up_axis.clone());
        meters = meters.or(s.layers[l].layer.meters_per_unit);
    }
    let root: Vec<Opinion> =
        stack.iter().map(|&layer| Opinion { stack: stack.clone(), layer, prim: 0, from: "".into(), to: "".into() }).collect();
    s.root = Rc::new(root);
    let root = s.root.clone();
    s.walk(&root, "", &ONE, None, 0);
    if s.parts.is_empty() {
        let missing = s.notes.iter().map(|n| format!("\n{n}")).collect::<String>();
        return Err(format!("There are no surfaces in this USD file.{missing}"));
    }
    let top = json!({"up": up.unwrap_or("Y".into()), "meters": meters.unwrap_or(0.01), "notes": s.notes, "materials": s.materials, "parts": s.parts});
    std::fs::write(folder.join("scene.bin"), &s.bin).map_err(|e| format!("There is no room to unpack this file: {e}."))?;
    std::fs::write(folder.join("scene.json"), top.to_string()).map_err(|e| format!("There is no room to unpack this file: {e}."))
}

fn is_usd(name: &str) -> bool {
    let n = name.to_lowercase();
    [".usd", ".usda", ".usdc"].iter().any(|e| n.ends_with(e))
}

/// `name` as seen from the entry `from` of an archive.
fn beside(from: &str, name: &str) -> String {
    let mut parts: Vec<&str> = from.split('/').collect();
    parts.pop();
    for p in name.split('/') {
        match p {
            "" | "." => {}
            ".." => drop(parts.pop()),
            p => parts.push(p),
        }
    }
    parts.join("/")
}

fn nums(p: Option<&Prop>) -> Option<&[f64]> {
    match p?.value.as_ref()? {
        Val::Num(v) => Some(v),
        _ => None,
    }
}

fn token(p: Option<&Prop>) -> Option<&str> {
    match p?.value.as_ref()? {
        Val::Tok(v) => v.first().map(String::as_str),
        _ => None,
    }
}

impl<'a> Scene<'a> {
    fn note(&mut self, text: impl Into<String>) {
        let text = text.into();
        if self.notes.len() < 50 && !self.notes.contains(&text) {
            self.notes.push(text);
        }
    }

    // ------------------------------------------------------------------------------------------------ files

    fn zip(&mut self, path: &Path) -> Option<Rc<(Vec<u8>, ZipArchive)>> {
        if !self.zips.contains_key(path) {
            let read = std::fs::read(path).ok().and_then(|b| lenient::parse(&b, 65_536).ok().map(|z| Rc::new((b, z))));
            self.zips.insert(path.into(), read);
        }
        self.zips.get(path)?.clone()
    }

    fn bytes(&mut self, place: &Place) -> Option<Vec<u8>> {
        match place {
            Place::Disk(p) => std::fs::read(p).ok(),
            Place::Inside(zip, name) => {
                let z = self.zip(zip)?;
                let e = z.1.entries.iter().find(|e| e.name == *name).or_else(|| z.1.entries.iter().find(|e| e.name.eq_ignore_ascii_case(name)))?;
                lenient::read_entry(&z.0, e, 2 << 30).ok()
            }
        }
    }

    /// The file `asset` that the layer at `from` names. Only files on this computer: nothing is fetched.
    fn locate(&self, from: &Place, asset: &str) -> Option<Place> {
        let mut asset = asset.replace('\\', "/");
        if asset.starts_with("//") || asset.contains("://") || asset.contains('\0') {
            return None;
        }
        // "scene.usdz[inside/part.usda]"
        let inner = asset.strip_suffix(']').and_then(|a| a.split_once('[')).map(|(a, b)| (a.to_string(), b.to_string()));
        if let Some((zip, name)) = inner {
            let Place::Disk(p) = self.locate(from, &zip)? else { return None };
            return Some(Place::Inside(p, name));
        }
        match from {
            Place::Inside(zip, name) => Some(Place::Inside(zip.clone(), beside(name, &asset))),
            Place::Disk(p) => {
                if let Some(rest) = asset.strip_prefix("file:") {
                    asset = rest.to_string();
                }
                Some(Place::Disk(p.parent()?.join(asset)))
            }
        }
    }

    fn add(&mut self, place: Place, layer: Layer) -> usize {
        // (the prims of variants have the path of their owner: they aren't found by it)
        let mut inside = vec![false; layer.prims.len()];
        let mut open = vec![0usize];
        while let Some(i) = open.pop() {
            if let (Some(p), Some(seen)) = (layer.prims.get(i), inside.get_mut(i)) {
                if !std::mem::replace(seen, true) {
                    open.extend(&p.children);
                }
            }
        }
        let paths = layer.prims.iter().enumerate().filter(|(i, _)| inside[*i]).map(|(i, p)| (p.path.clone(), i)).collect();
        let id = self.layers.len();
        self.known.insert(place.clone(), Some(id));
        self.layers.push(Loaded { layer, place, paths });
        id
    }

    fn load(&mut self, from: usize, asset: &str) -> Option<usize> {
        let place = self.locate(&self.layers.get(from)?.place, asset)?;
        if let Some(known) = self.known.get(&place) {
            return *known;
        }
        self.known.insert(place.clone(), None);
        if self.layers.len() > 5000 {
            return None;
        }
        let file = asset.rsplit(['/', '\\']).next().unwrap_or(asset).to_string();
        let mut place = place;
        let mut data = self.bytes(&place);
        if let (Some(d), Place::Disk(p)) = (&data, &place) {
            if lenient::looks_like_zip(d) {
                let p = p.clone();
                let first = self.zip(&p)?.1.entries.iter().find(|e| is_usd(&e.name)).map(|e| e.name.clone())?;
                place = Place::Inside(p, first);
                data = self.bytes(&place);
            }
        }
        let Some(data) = data else {
            self.missing += 1;
            match self.missing {
                1..=6 => self.note(format!("A part of the scene is in another file that isn't there: {file}")),
                7 => self.note("More files with parts of the scene are missing. Keep all of them in the same folders as when the scene was made."),
                _ => {}
            }
            return None;
        };
        match read_layer(&data) {
            Ok(layer) => Some(self.add(place, layer)),
            Err(_) => {
                self.note(format!("A part of the scene is in another file that could not be read: {file}"));
                None
            }
        }
    }

    fn stack(&mut self, layer: usize) -> Rc<Vec<usize>> {
        if let Some(s) = self.stacks.get(&layer) {
            return s.clone();
        }
        let mut all = vec![layer];
        self.stacks.insert(layer, Rc::new(all.clone()));
        for name in self.layers[layer].layer.sublayers.clone() {
            if let Some(l) = self.load(layer, &name) {
                for &k in self.stack(l).iter() {
                    if !all.contains(&k) {
                        all.push(k);
                    }
                }
            }
        }
        let all = Rc::new(all);
        self.stacks.insert(layer, all.clone());
        all
    }

    // ------------------------------------------------------------------------------------------------ putting layers together

    /// Adds what references, payloads and variants bring to the prim called `path`, the strongest first.
    fn expand(&mut self, own: Vec<Opinion>, path: &str, out: &mut Vec<Opinion>, picks: &mut Vec<(String, String)>, depth: usize) {
        for o in own {
            self.opinions += 1;
            if depth > 48 || self.opinions > MAX_OPINIONS || out.len() > 5000 {
                return;
            }
            let Some(p) = self.layers[o.layer].layer.prims.get(o.prim) else { continue };
            let (selection, variants) = (p.selection.clone(), p.variants.clone());
            let (references, externals) = (p.references.clone(), p.externals.clone());
            out.push(o.clone());
            for s in selection {
                if !picks.iter().any(|k| k.0 == s.0) {
                    picks.push(s);
                }
            }
            for (set, name, prim) in variants {
                if picks.iter().any(|k| k.0 == set && k.1 == name) {
                    self.expand(vec![Opinion { prim, ..o.clone() }], path, out, picks, depth + 1);
                }
            }
            for target in references {
                let list = self.find(&o.stack, &target, path);
                self.expand(list, path, out, picks, depth + 1);
            }
            for (file, target) in externals {
                let Some(l) = self.load(o.layer, &file) else { continue };
                let stack = self.stack(l);
                let target = if target.is_empty() {
                    let first = &self.layers[l].layer;
                    let named = first.default_prim.as_ref().map(|n| format!("/{}", n.trim_start_matches('/')));
                    match named.or_else(|| first.prims.first()?.children.first().and_then(|c| first.prims.get(*c)).map(|p| p.path.clone())) {
                        Some(t) => t,
                        None => continue,
                    }
                } else {
                    target
                };
                let list = self.find(&stack, &target, path);
                self.expand(list, path, out, picks, depth + 1);
            }
        }
    }

    fn find(&self, stack: &Rc<Vec<usize>>, target: &str, to: &str) -> Vec<Opinion> {
        let (from, to): (Rc<str>, Rc<str>) = (target.into(), to.into());
        let one = |&layer: &usize| {
            let prim = *self.layers[layer].paths.get(target)?;
            Some(Opinion { stack: stack.clone(), layer, prim, from: from.clone(), to: to.clone() })
        };
        stack.iter().filter_map(one).collect()
    }

    /// The names of the children, and what is said about each before references are followed.
    fn children(&self, of: &Opinions) -> Vec<(String, Vec<Opinion>)> {
        let mut list: Vec<(String, Vec<Opinion>)> = Vec::new();
        let mut at: HashMap<&str, usize> = HashMap::new();
        for o in of.iter() {
            let l = &self.layers[o.layer].layer;
            for &c in l.prims.get(o.prim).map(|p| p.children.as_slice()).unwrap_or_default() {
                let Some(p) = l.prims.get(c) else { continue };
                let i = *at.entry(&p.name).or_insert_with(|| {
                    list.push((p.name.clone(), Vec::new()));
                    list.len() - 1
                });
                list[i].1.push(Opinion { prim: c, ..o.clone() });
            }
        }
        list
    }

    fn compose(&mut self, own: Vec<Opinion>, path: &str) -> Opinions {
        let mut out = Vec::new();
        self.expand(own, path, &mut out, &mut Vec::new(), 0);
        Rc::new(out)
    }

    /// The prim called `path` in the whole scene.
    fn at(&mut self, path: &str) -> Option<Opinions> {
        if path.is_empty() || path == "/" {
            return Some(self.root.clone());
        }
        if let Some(known) = self.prims.get(path) {
            return Some(known.clone());
        }
        let (parent, name) = path.rsplit_once('/')?;
        if parent.matches('/').count() > 200 {
            return None;
        }
        let parent = self.at(parent)?;
        let own = self.children(&parent).into_iter().find(|c| c.0 == name)?.1;
        let done = self.compose(own, path);
        self.prims.insert(path.into(), done.clone());
        Some(done)
    }

    fn prop(&self, of: &Opinions, name: &str) -> Option<(&Prop, usize)> {
        let all = of.iter().enumerate().filter_map(|(i, o)| Some((self.layers[o.layer].layer.prims.get(o.prim)?.props.get(name)?, i)));
        let mut first = None;
        for (p, i) in all {
            if p.value.is_some() || p.connect.is_some() {
                return Some((p, i));
            }
            first = first.or(Some((p, i)));
        }
        first
    }

    fn value(&self, of: &Opinions, name: &str) -> Option<&Prop> {
        self.prop(of, name).map(|p| p.0)
    }

    fn kind(&self, of: &Opinions) -> &str {
        of.iter().filter_map(|o| self.layers[o.layer].layer.prims.get(o.prim)).map(|p| p.type_name.as_str()).find(|t| !t.is_empty()).unwrap_or("")
    }

    /// A path written in one of the layers as a path of the whole scene.
    fn named(&self, o: &Opinion, path: &str) -> String {
        match path.strip_prefix(&*o.from) {
            Some(rest) if rest.is_empty() || rest.starts_with(['/', '.']) || o.from.is_empty() => format!("{}{rest}", o.to),
            _ => path.into(),
        }
    }

    fn target(&self, of: &Opinions, name: &str) -> Vec<String> {
        for o in of.iter() {
            let Some(p) = self.layers[o.layer].layer.prims.get(o.prim).and_then(|p| p.props.get(name)) else { continue };
            if let Some(Val::Path(list)) = &p.value {
                return list.iter().map(|t| self.named(o, t)).collect();
            }
        }
        Vec::new()
    }

    fn connected(&self, of: &Opinions, name: &str) -> Option<String> {
        for o in of.iter() {
            if let Some(p) = self.layers[o.layer].layer.prims.get(o.prim).and_then(|p| p.props.get(name)) {
                if let Some(c) = &p.connect {
                    return Some(self.named(o, c));
                }
                if p.value.is_some() {
                    return None;
                }
            }
        }
        None
    }

    // ------------------------------------------------------------------------------------------------ the scene

    fn placed(&self, of: &Opinions) -> (M4, bool) {
        let order = match self.value(of, "xformOpOrder").and_then(|p| p.value.as_ref()) {
            Some(Val::Tok(v)) => v.clone(),
            _ => return (ONE, false),
        };
        let (mut m, mut reset) = (ONE, false);
        for name in &order {
            if name == "!resetXformStack!" {
                (m, reset) = (ONE, true);
                continue;
            }
            let (back, name) = match name.strip_prefix("!invert!") {
                Some(n) => (true, n),
                None => (false, name.as_str()),
            };
            let Some(v) = nums(self.value(of, name)) else { continue };
            let g = |i: usize| v.get(i).copied().unwrap_or(0.0);
            let turn = |axis: usize, deg: f64| {
                let (s, c) = deg.to_radians().sin_cos();
                let (a, b) = ((axis + 1) % 3, (axis + 2) % 3);
                let mut t = ONE;
                (t[a][a], t[a][b], t[b][a], t[b][b]) = (c, -s, s, c);
                t
            };
            let mut t = ONE;
            match name.split(':').nth(1).unwrap_or("") {
                "translate" => (t[0][3], t[1][3], t[2][3]) = (g(0), g(1), g(2)),
                "scale" => (t[0][0], t[1][1], t[2][2]) = (g(0), g(1), g(2)),
                "rotateX" => t = turn(0, g(0)),
                "rotateY" => t = turn(1, g(0)),
                "rotateZ" => t = turn(2, g(0)),
                "orient" => {
                    let l = (g(0).powi(2) + g(1).powi(2) + g(2).powi(2) + g(3).powi(2)).sqrt().max(1e-12);
                    t = quat([g(0) / l, g(1) / l, g(2) / l, g(3) / l]);
                }
                "transform" if v.len() >= 16 => t = std::array::from_fn(|r| std::array::from_fn(|c| v[c * 4 + r])),
                r if r.len() == 9 && r.starts_with("rotate") => {
                    // rotateXYZ turns around X first.
                    for a in r.bytes().skip(6) {
                        let axis = usize::from(a.saturating_sub(b'X')).min(2);
                        t = mul(&turn(axis, g(axis)), &t);
                    }
                }
                _ => {}
            }
            if back {
                t = inverse(&t).unwrap_or(ONE);
            }
            m = mul(&m, &t);
        }
        (m, reset)
    }

    fn walk(&mut self, of: &Opinions, path: &str, at: &M4, bound: Option<String>, depth: usize) {
        if depth > 200 || self.corners > MAX_CORNERS || self.opinions > MAX_OPINIONS {
            self.note("The scene is too big: a part of it was left out.");
            return;
        }
        for (name, own) in self.children(of) {
            let path = format!("{path}/{name}");
            let prim = self.compose(own, &path);
            let specs: Vec<_> = prim.iter().filter_map(|o| self.layers[o.layer].layer.prims.get(o.prim)).collect();
            let class = specs.first().is_some_and(|p| p.specifier == Specifier::Class);
            let defined = !class && specs.iter().any(|p| p.specifier == Specifier::Def);
            if !defined || specs.iter().find_map(|p| p.active) == Some(false) {
                continue;
            }
            let purpose = token(self.value(&prim, "purpose")).unwrap_or("default");
            if token(self.value(&prim, "visibility")) == Some("invisible") || matches!(purpose, "guide" | "proxy") {
                continue;
            }
            let (own, reset) = self.placed(&prim);
            let at = if reset { own } else { mul(at, &own) };
            let bound = self.binding(&prim).or(bound.clone());
            let kind = self.kind(&prim).to_string();
            match kind.as_str() {
                "Material" | "Shader" | "NodeGraph" | "GeomSubset" => continue,
                "Mesh" => self.mesh(&prim, &path, &name, &at, bound.as_deref()),
                "Cube" | "Sphere" | "Cylinder" | "Cylinder_1" | "Cone" | "Capsule" | "Capsule_1" | "Plane" => {
                    self.solid(&prim, &kind, &path, &name, &at, bound.as_deref());
                }
                "PointInstancer" => {
                    self.instances(&prim, &at, bound, depth);
                    continue; // (what it copies often lies inside it, and is no part of the scene by itself)
                }
                "BasisCurves" | "NurbsCurves" | "Points" | "NurbsPatch" | "TetMesh" | "Volume" => {
                    self.note("Curves, points and NURBS surfaces were left out: only meshes can be painted on.");
                }
                _ => {}
            }
            self.walk(&prim, &path, &at, bound, depth + 1);
        }
    }

    fn instances(&mut self, prim: &Opinions, at: &M4, bound: Option<String>, depth: usize) {
        let list = |n: &str| nums(self.value(prim, n)).map(<[f64]>::to_vec).unwrap_or_default();
        let (which, places, turns, sizes) = (list("protoIndices"), list("positions"), list("orientations"), list("scales"));
        let hidden = list("invisibleIds");
        let ids = list("ids");
        let models = self.target(prim, "prototypes");
        for (i, w) in which.iter().enumerate() {
            let id = ids.get(i).copied().unwrap_or(i as f64);
            let (Some(model), Some(p)) = (models.get(*w as usize), places.get(3 * i..3 * i + 3)) else { continue };
            if hidden.contains(&id) || self.corners > MAX_CORNERS {
                continue;
            }
            let mut m = turns.get(4 * i..4 * i + 4).map_or(ONE, |q| quat([q[0], q[1], q[2], q[3]]));
            if let Some(s) = sizes.get(3 * i..3 * i + 3) {
                for row in m.iter_mut().take(3) {
                    for c in 0..3 {
                        row[c] *= s[c];
                    }
                }
            }
            (m[0][3], m[1][3], m[2][3]) = (p[0], p[1], p[2]);
            let model = model.clone();
            let Some((parent, name)) = model.rsplit_once('/') else { continue };
            let Some(parent_prim) = self.at(parent) else { continue };
            // Only this child of the parent.
            let Some((_, own)) = self.children(&parent_prim).into_iter().find(|c| c.0 == name) else { continue };
            let one = Rc::new(self.compose(own, &model).to_vec());
            let (own, _) = self.placed(&one);
            let at = mul(&mul(at, &m), &own);
            let bound = self.binding(&one).or(bound.clone());
            let kind = self.kind(&one).to_string();
            match kind.as_str() {
                "Mesh" => self.mesh(&one, &model, name, &at, bound.as_deref()),
                "Cube" | "Sphere" | "Cylinder" | "Cone" | "Capsule" | "Plane" => self.solid(&one, &kind, &model, name, &at, bound.as_deref()),
                _ => {}
            }
            self.walk(&one, &model, &at, bound, depth + 1);
        }
    }

    fn binding(&self, of: &Opinions) -> Option<String> {
        ["material:binding:full", "material:binding", "material:binding:preview"].iter().find_map(|n| self.target(of, n).into_iter().next())
    }

    fn floats(&mut self, v: impl Iterator<Item = f64>) -> Value {
        let from = self.bin.len() / 4;
        self.bin.extend(v.flat_map(|f| (f as f32).to_le_bytes()));
        json!([from, self.bin.len() / 4 - from])
    }

    fn whole(&mut self, v: impl Iterator<Item = u32>) -> Value {
        let from = self.bin.len() / 4;
        self.bin.extend(v.flat_map(u32::to_le_bytes));
        json!([from, self.bin.len() / 4 - from])
    }

    /// The values of primvar `name`, `size` numbers for each corner.
    fn per_corner(&self, of: &Opinions, name: &str, size: usize, counts: &[f64], corners: &[f64], points: usize) -> Option<Vec<f64>> {
        let p = self.value(of, name)?;
        let v = nums(Some(p))?;
        let index = nums(self.value(of, &format!("{name}:indices"))).filter(|i| !i.is_empty());
        let n = index.map_or(v.len() / size, <[f64]>::len);
        let how = p.interpolation.as_deref().unwrap_or("");
        // Files that don't say it right show it by their numbers.
        let how = match how {
            "faceVarying" | "vertex" | "varying" | "uniform" | "constant" => how,
            _ if n == corners.len() => "faceVarying",
            _ if n == points => "vertex",
            _ if n == counts.len() => "uniform",
            _ => "constant",
        };
        let mut out = Vec::with_capacity(corners.len() * size);
        let mut put = |i: usize| {
            let k = index.map_or(i, |x| x.get(i).map_or(usize::MAX, |k| *k as usize));
            match k.checked_mul(size).and_then(|k| v.get(k..k + size)) {
                Some(s) => out.extend_from_slice(s),
                None => out.extend(std::iter::repeat_n(0.0, size)),
            }
        };
        match how {
            "faceVarying" => (0..corners.len()).for_each(put),
            "vertex" | "varying" => corners.iter().for_each(|c| put(*c as usize)),
            "uniform" => counts.iter().enumerate().for_each(|(f, c)| (0..*c as usize).for_each(|_| put(f))),
            _ => (0..corners.len()).for_each(|_| put(0)),
        }
        (out.len() == corners.len() * size).then_some(out)
    }

    fn mesh(&mut self, prim: &Opinions, path: &str, name: &str, at: &M4, bound: Option<&str>) {
        let list = |n: &str| nums(self.value(prim, n)).map(<[f64]>::to_vec).unwrap_or_default();
        let (points, counts, corners) = (list("points"), list("faceVertexCounts"), list("faceVertexIndices"));
        let (points_n, faces) = (points.len() / 3, counts.len());
        let total: f64 = counts.iter().sum();
        if points_n == 0 || faces == 0 || counts.iter().any(|c| *c < 0.0) || total != corners.len() as f64 {
            if faces > 0 {
                self.note(format!("“{name}” is damaged and was left out."));
            }
            return;
        }
        let shown = self.value(prim, "primvars:displayColor").and_then(|p| nums(Some(p))).and_then(|v| v.get(..3)).map(|v| [v[0], v[1], v[2]]);
        let (mut material, set) = self.material(bound, shown);
        // Parts of the mesh with materials of their own.
        let mut of_face: Vec<u32> = Vec::new();
        for (sub, own) in self.children(prim) {
            let sub_path = format!("{path}/{sub}");
            let sub = self.compose(own, &sub_path);
            if self.kind(&sub) != "GeomSubset" || token(self.value(&sub, "elementType")).is_some_and(|t| t != "face") {
                continue;
            }
            let Some(to) = self.binding(&sub) else { continue };
            let list = nums(self.value(&sub, "indices")).map(<[f64]>::to_vec).unwrap_or_default();
            let (m, _) = self.material(Some(&to), shown);
            if of_face.is_empty() {
                of_face = vec![material as u32; faces];
            }
            for i in list {
                if let Some(f) = of_face.get_mut(i as usize) {
                    *f = m as u32;
                }
            }
        }
        if !of_face.is_empty() && of_face.iter().all(|m| *m == of_face[0]) {
            material = of_face[0] as usize;
            of_face.clear();
        }
        // The places in the texture: the set the material asks for, or the usual names, or the only one there is.
        let mut sets: Vec<String> = Vec::new();
        if !set.is_empty() {
            sets.push(format!("primvars:{set}"));
        }
        sets.extend(["st", "UVMap", "map1", "st0", "uv", "Texture_uv", "st_0"].iter().map(|n| format!("primvars:{n}")));
        let mut other: Vec<String> = Vec::new();
        for o in prim.iter() {
            for (n, p) in self.layers[o.layer].layer.prims.get(o.prim).into_iter().flat_map(|p| &p.props) {
                if n.starts_with("primvars:") && (p.type_name.starts_with("texCoord2") || p.type_name.starts_with("float2[")) {
                    other.push(n.clone());
                }
            }
        }
        other.sort();
        sets.extend(other);
        let uvs = sets.iter().find_map(|n| self.per_corner(prim, n, 2, &counts, &corners, points_n));
        let normals = ["primvars:normals", "normals"].iter().find_map(|n| {
            let p = self.value(prim, n)?;
            // (these are "vertex" when nothing is said)
            let _ = nums(Some(p)).filter(|v| v.len() >= 3)?;
            self.per_corner(prim, n, 3, &counts, &corners, points_n)
        });
        let flipped = token(self.value(prim, "orientation")) == Some("leftHanded");
        // The way the corners run round each face.
        let mut order: Vec<usize> = (0..corners.len()).collect();
        if flipped {
            let mut from = 0;
            for c in &counts {
                order[from..from + *c as usize].reverse();
                from += *c as usize;
            }
        }
        self.corners += corners.len();
        let mut part = json!({"name": name, "m": at.concat(), "material": material});
        part["points"] = self.floats(points[..points_n * 3].iter().copied());
        part["counts"] = self.whole(counts.iter().map(|c| *c as u32));
        part["corners"] = self.whole(order.iter().map(|i| corners[*i] as u32));
        if let Some(v) = uvs {
            part["uvs"] = self.floats(order.iter().flat_map(|i| [v[2 * i], 1.0 - v[2 * i + 1]]));
        }
        if let Some(v) = normals {
            part["normals"] = self.floats(order.iter().flat_map(|i| [v[3 * i], v[3 * i + 1], v[3 * i + 2]]));
        }
        if !of_face.is_empty() {
            part["faces"] = self.whole(of_face.into_iter());
        }
        self.parts.push(part);
    }

    /// Basic shapes, which USD describes by their sizes.
    fn solid(&mut self, prim: &Opinions, kind: &str, _path: &str, name: &str, at: &M4, bound: Option<&str>) {
        let one = |n: &str, usual: f64| nums(self.value(prim, n)).and_then(|v| v.first().copied()).unwrap_or(usual);
        let shown = nums(self.value(prim, "primvars:displayColor")).and_then(|v| v.get(..3)).map(|v| [v[0], v[1], v[2]]);
        let (radius, height, size) = (one("radius", if kind.starts_with("Capsule") { 0.5 } else { 1.0 }), one("height", if kind.starts_with("Capsule") { 1.0 } else { 2.0 }), one("size", 2.0));
        let (width, length) = (one("width", 2.0), one("length", 2.0));
        let axis = token(self.value(prim, "axis")).unwrap_or("Z").to_string();
        let (material, _) = self.material(bound, shown);
        // Rows of (distance from the axis, height, how far along the outline): turned around Z.
        const AROUND: usize = 48;
        let mut points: Vec<[f64; 3]> = Vec::new();
        let (mut counts, mut corners, mut uvs): (Vec<u32>, Vec<u32>, Vec<[f64; 2]>) = Default::default();
        let mut angle = 180.0;
        let outline: Vec<(f64, f64)> = match kind {
            "Cube" => {
                let h = size / 2.0;
                angle = 30.0;
                for f in 0..6 {
                    let (a, s) = (f / 2, if f % 2 == 0 { 1.0 } else { -1.0 });
                    let base = points.len() as u32;
                    for (u, v) in [(-1.0, -1.0), (1.0, -1.0), (1.0, 1.0), (-1.0, 1.0)] {
                        let mut p = [0.0; 3];
                        (p[a], p[(a + 1) % 3], p[(a + 2) % 3]) = (s * h, u * s * h, v * h);
                        points.push(p);
                        // (a layout of 3 x 2 squares)
                        uvs.push([((f % 3) as f64 + (u + 1.0) / 2.0) / 3.0, ((f / 3) as f64 + (1.0 - v) / 2.0) / 2.0]);
                    }
                    counts.push(4);
                    corners.extend([base, base + 1, base + 2, base + 3]);
                }
                Vec::new()
            }
            "Plane" => {
                for (u, v) in [(-1.0, -1.0), (1.0, -1.0), (1.0, 1.0), (-1.0, 1.0)] {
                    points.push([u * width / 2.0, v * length / 2.0, 0.0]);
                    uvs.push([(u + 1.0) / 2.0, (1.0 - v) / 2.0]);
                }
                counts.push(4);
                corners.extend([0, 1, 2, 3]);
                Vec::new()
            }
            "Sphere" => (0..=24).map(|i| f64::from(i) / 24.0 * std::f64::consts::PI).map(|a| (radius * a.sin(), -radius * a.cos())).collect(),
            "Cone" => {
                angle = 40.0;
                vec![(0.0, -height / 2.0), (radius, -height / 2.0), (0.0, height / 2.0)]
            }
            k if k.starts_with("Capsule") => {
                let half = |from: i32| (from..=from + 12).map(|i| f64::from(i) / 24.0 * std::f64::consts::PI);
                let low = half(0).map(|a| (radius * a.sin(), -radius * a.cos() - height / 2.0));
                low.chain(half(12).map(|a| (radius * a.sin(), -radius * a.cos() + height / 2.0))).collect()
            }
            _ => {
                angle = 40.0;
                vec![(0.0, -height / 2.0), (radius, -height / 2.0), (radius, height / 2.0), (0.0, height / 2.0)]
            }
        };
        if !outline.is_empty() {
            let mut run = vec![0.0];
            for w in outline.windows(2) {
                run.push(run[run.len() - 1] + (w[1].0 - w[0].0).hypot(w[1].1 - w[0].1));
            }
            let whole = run[run.len() - 1].max(1e-12);
            for (r, h) in &outline {
                for k in 0..AROUND {
                    let a = k as f64 / AROUND as f64 * std::f64::consts::TAU;
                    points.push([r * a.cos(), r * a.sin(), *h]);
                }
            }
            for i in 0..outline.len() - 1 {
                for k in 0..AROUND {
                    let (l, n) = (i * AROUND, (k + 1) % AROUND);
                    let u = |k: usize| k as f64 / AROUND as f64;
                    let v = |i: usize| 1.0 - run[i] / whole;
                    let all = [(l + k, u(k), v(i)), (l + n, u(k + 1), v(i)), (l + AROUND + n, u(k + 1), v(i + 1)), (l + AROUND + k, u(k), v(i + 1))];
                    let skip = if outline[i].0.abs() < 1e-9 { Some(1) } else if outline[i + 1].0.abs() < 1e-9 { Some(2) } else { None };
                    let mut c = 0;
                    for (j, (p, u, v)) in all.into_iter().enumerate() {
                        if Some(j) != skip {
                            // (the points on the axis are one point)
                            let row = p / AROUND;
                            corners.push(if outline[row].0.abs() < 1e-9 { row * AROUND } else { p } as u32);
                            uvs.push([u, v]);
                            c += 1;
                        }
                    }
                    counts.push(c);
                }
            }
        }
        let turn = |p: &[f64; 3]| match axis.as_str() {
            "X" => [p[2], p[0], p[1]],
            "Y" => [p[1], p[2], p[0]],
            _ => *p,
        };
        self.corners += corners.len();
        let mut part = json!({"name": name, "m": at.concat(), "material": material, "angle": angle});
        part["points"] = self.floats(points.iter().flat_map(turn).collect::<Vec<_>>().into_iter());
        part["counts"] = self.whole(counts.into_iter());
        part["corners"] = self.whole(corners.into_iter());
        part["uvs"] = self.floats(uvs.into_iter().flatten());
        self.parts.push(part);
    }

    // ------------------------------------------------------------------------------------------------ materials

    /// The number of the material and the name of the texture places its color picture wants.
    fn material(&mut self, path: Option<&str>, shown: Option<[f64; 3]>) -> (usize, String) {
        let key = match (path, shown) {
            (Some(p), _) => p.to_string(),
            (None, Some(c)) => format!("{c:?}"),
            _ => String::new(),
        };
        if let Some(m) = self.material_of.get(&key) {
            return m.clone();
        }
        let mut m = json!({"name": path.and_then(|p| p.rsplit('/').next()).unwrap_or("Material"), "maps": {}});
        if let Some(c) = shown {
            m["color"] = json!(c);
        }
        let mut set = String::new();
        if let Some(prim) = path.and_then(|p| self.at(p)) {
            self.surface(&prim, path.unwrap_or(""), &mut m, &mut set);
        }
        // The same material brought in several times is one material.
        let known = self.materials.iter().position(|k| *k == m);
        let done = (known.unwrap_or(self.materials.len()), set);
        if known.is_none() {
            self.materials.push(m);
        }
        self.material_of.insert(key, done.clone());
        done
    }

    fn surface(&mut self, prim: &Opinions, path: &str, m: &mut Value, set: &mut String) {
        // The shader the material names; else the first one inside that says something known.
        let mut shaders: Vec<String> = Vec::new();
        for out in ["outputs:surface", "outputs:mdl:surface", "outputs:mtlx:surface", "outputs:arnold:surface", "outputs:ri:surface"] {
            if let Some(to) = self.connected(prim, out) {
                shaders.push(to.split('.').next().unwrap_or("").to_string());
            }
        }
        let mut open = vec![(prim.clone(), path.to_string())];
        while let Some((p, at)) = open.pop() {
            if shaders.len() > 200 {
                break;
            }
            for (name, own) in self.children(&p) {
                let at = format!("{at}/{name}");
                let c = self.compose(own, &at);
                if self.kind(&c) == "Shader" {
                    shaders.push(at.clone());
                }
                open.push((c, at));
            }
        }
        const INPUTS: [(&str, &[&str], usize); 6] = [
            ("color", &["diffuseColor", "base_color", "baseColor", "diffuse_color_constant", "diffuse_color", "color"], 3),
            ("roughness", &["roughness", "specular_roughness", "reflection_roughness_constant"], 1),
            ("metal", &["metallic", "metalness", "metallic_constant"], 1),
            ("glow", &["emissiveColor", "emission_color", "emissive_color"], 3),
            ("normal", &["normal", "normalCamera"], 3),
            ("bump", &["displacement"], 1),
        ];
        // The names NVIDIA's materials give their pictures.
        const PICTURES: [(&str, &[&str]); 5] = [
            ("color", &["diffuse_texture", "BaseColor_Tex", "albedo_texture"]),
            ("roughness", &["reflectionroughness_texture"]),
            ("metal", &["metallic_texture"]),
            ("glow", &["emissive_color_texture"]),
            ("normal", &["normalmap_texture"]),
        ];
        for shader in shaders {
            let Some(s) = self.at(&shader) else { continue };
            let known = INPUTS.iter().take(3).flat_map(|i| i.1).any(|n| self.value(&s, &format!("inputs:{n}")).is_some())
                || PICTURES.iter().flat_map(|i| i.1).any(|n| self.value(&s, &format!("inputs:{n}")).is_some());
            let id = token(self.value(&s, "info:id")).unwrap_or("").to_string();
            if !known || id.contains("Texture") || id.contains("PrimvarReader") {
                continue;
            }
            for (what, names, size) in INPUTS {
                for n in names {
                    let input = format!("inputs:{n}");
                    if let Some(v) = nums(self.value(&s, &input)).filter(|v| v.len() >= size) {
                        match what {
                            "roughness" => m["rough"] = json!(v[0]),
                            "metal" => m["metal"] = json!(v[0]),
                            "color" | "glow" => m[what] = json!(v[..3]),
                            _ => {}
                        }
                    }
                    let Some(from) = self.connected(&s, &input) else { continue };
                    if let Some((picture, name)) = self.picture(&from, what, 0) {
                        m["maps"][what] = picture;
                        if what == "color" || set.is_empty() {
                            *set = name;
                        }
                    } else if let Some(v) = self.passed_on(&from, 0) {
                        match what {
                            "roughness" => m["rough"] = json!(v[0]),
                            "metal" => m["metal"] = json!(v[0]),
                            "color" | "glow" if v.len() >= 3 => m[what] = json!(v[..3]),
                            _ => {}
                        }
                    }
                    break;
                }
            }
            for (what, names) in PICTURES {
                for n in names {
                    if let Some(p) = self.file(&s, &format!("inputs:{n}"), 0) {
                        m["maps"][what] = p;
                        break;
                    }
                }
            }
            return;
        }
    }

    /// A number handed on by the inputs of a material or a group of nodes.
    fn passed_on(&mut self, from: &str, depth: usize) -> Option<Vec<f64>> {
        let (path, name) = from.split_once('.')?;
        let s = self.at(path)?;
        if let Some(v) = nums(self.value(&s, name)).filter(|v| !v.is_empty()) {
            return Some(v.to_vec());
        }
        if depth > 8 {
            return None;
        }
        let next = self.connected(&s, name)?;
        self.passed_on(&next, depth + 1)
    }

    /// The picture behind the output `from` ("/path/to/shader.outputs:rgb"), and the texture places it uses.
    fn picture(&mut self, from: &str, what: &str, depth: usize) -> Option<(Value, String)> {
        if depth > 12 {
            return None;
        }
        let (path, output) = from.split_once('.')?;
        let s = self.at(path)?;
        if let Some(mut file) = self.file(&s, "inputs:file", 0) {
            let channel = match output.rsplit(':').next() {
                Some("r") => Some(0),
                Some("g") => Some(1),
                Some("b") => Some(2),
                Some("a") => Some(3),
                _ if matches!(what, "roughness" | "metal" | "bump") => Some(0),
                _ => None,
            };
            if let Some(c) = channel {
                file["channel"] = json!(c);
            }
            let mut set = String::new();
            if let Some(reader) = self.connected(&s, "inputs:st") {
                set = self.places(&reader, 0).unwrap_or_default();
            }
            return Some((file, set));
        }
        // A node in between: follow what comes in, the likely names first.
        if let Some(next) = self.connected(&s, output) {
            return self.picture(&next, what, depth + 1);
        }
        let mut inputs: Vec<String> = Vec::new();
        for o in s.iter() {
            for (n, p) in self.layers[o.layer].layer.prims.get(o.prim).into_iter().flat_map(|p| &p.props) {
                if n.starts_with("inputs:") && p.connect.is_some() && !inputs.contains(n) {
                    inputs.push(n.clone());
                }
            }
        }
        inputs.sort_by_key(|n| (!["inputs:in", "inputs:in1", "inputs:input"].contains(&n.as_str()), n.clone()));
        inputs.iter().find_map(|n| self.connected(&s, n).and_then(|next| self.picture(&next, what, depth + 1)))
    }

    fn places(&mut self, from: &str, depth: usize) -> Option<String> {
        let s = self.at(from.split('.').next()?)?;
        if let Some(v) = token(self.value(&s, "inputs:varname")) {
            return Some(v.to_string());
        }
        if depth > 6 {
            return None;
        }
        if let Some(next) = self.connected(&s, "inputs:varname") {
            let (path, name) = next.split_once('.')?;
            let owner = self.at(path)?;
            return token(self.value(&owner, name)).map(str::to_string);
        }
        let next = self.connected(&s, "inputs:in")?;
        self.places(&next, depth + 1)
    }

    /// The picture file that input `name` holds or is handed.
    fn file(&mut self, s: &Opinions, name: &str, depth: usize) -> Option<Value> {
        let (asset, at) = {
            let (p, at) = self.prop(s, name)?;
            (token(Some(p)).unwrap_or("").to_string(), at)
        };
        if asset.is_empty() {
            let next = self.connected(s, name)?;
            let (path, name) = next.split_once('.')?;
            if depth > 8 {
                return None;
            }
            let owner = self.at(path)?;
            return self.file(&owner, name, depth + 1);
        }
        let place = self.locate(&self.layers[s[at].layer].place, &asset)?;
        if let Some(known) = self.pictures.get(&place) {
            return Some(known.clone());
        }
        let mut v = Map::new();
        match &place {
            Place::Disk(p) => {
                v.insert("path".into(), json!(p.to_string_lossy()));
            }
            Place::Inside(_, inner) => {
                let ending: String = inner.rsplit('.').next().unwrap_or("png").chars().filter(char::is_ascii_alphanumeric).take(5).collect();
                let data = self.bytes(&place)?;
                self.files += 1;
                let file = format!("t{}.{ending}", self.files);
                std::fs::write(self.folder.join(&file), data).ok()?;
                v.insert("file".into(), json!(file));
                v.insert("path".into(), json!(inner));
            }
        }
        let v = Value::Object(v);
        self.pictures.insert(place, v.clone());
        Some(v)
    }
}

/// Real part first.
fn quat([w, x, y, z]: [f64; 4]) -> M4 {
    [
        [1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - w * z), 2.0 * (x * z + w * y), 0.0],
        [2.0 * (x * y + w * z), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - w * x), 0.0],
        [2.0 * (x * z - w * y), 2.0 * (y * z + w * x), 1.0 - 2.0 * (x * x + y * y), 0.0],
        [0.0, 0.0, 0.0, 1.0],
    ]
}
