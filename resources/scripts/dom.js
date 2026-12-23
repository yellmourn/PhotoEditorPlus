// The objects a .jsx script works with (app, documents, layers, File, ...), built on the small set of
// functions in ScriptHost (src/Script.cpp). Only what is listed here is available to scripts.
(function (host, G) {
"use strict";
var app, idNames = [""];
var prefs = { typename: "Preferences" };

// ---------------------------------------------------------------- names (BlendMode.MULTIPLY, ...)
function names(type, keys, values) {
    var o = {};
    keys.split(" ").forEach(function (k, i) {
        var v = Object.freeze({ name: k, value: values ? values[i] : i, typename: type, toString: function () { return type + "." + k; } });
        o[k] = v;
    });
    G[type] = o;
    return o;
}
var BM = names("BlendMode", "PASSTHROUGH NORMAL DISSOLVE DARKEN MULTIPLY COLORBURN LINEARBURN DARKERCOLOR LIGHTEN SCREEN COLORDODGE LINEARDODGE " +
    "LIGHTERCOLOR OVERLAY SOFTLIGHT HARDLIGHT VIVIDLIGHT LINEARLIGHT PINLIGHT HARDMIX DIFFERENCE EXCLUSION SUBTRACT DIVIDE HUE SATURATION COLORBLEND LUMINOSITY");
names("ColorBlendMode", "BEHIND CLEAR " + Object.keys(BM).join(" ").replace("COLORBLEND", "COLOR"),
    [1000, 1001].concat(Object.keys(BM).map(function (k) { return BM[k].value; })));
names("Units", "PIXELS INCHES CM MM POINTS PICAS PERCENT", ["px", "in", "cm", "mm", "pt", "pica", "%"]);
names("TypeUnits", "PIXELS POINTS MM", ["px", "pt", "mm"]);
names("DialogModes", "ALL ERROR NO");
names("SaveOptions", "SAVECHANGES DONOTSAVECHANGES PROMPTTOSAVECHANGES");
names("LayerKind", "NORMAL TEXT SOLIDFILL GRADIENTFILL PATTERNFILL SMARTOBJECT BRIGHTNESSCONTRAST LEVELS CURVES EXPOSURE VIBRANCE HUESATURATION " +
    "COLORBALANCE BLACKANDWHITE PHOTOFILTER CHANNELMIXER INVERSION POSTERIZE THRESHOLD GRADIENTMAP SELECTIVECOLOR COLORLOOKUP");
names("ElementPlacement", "PLACEATBEGINNING PLACEATEND PLACEBEFORE PLACEAFTER INSIDE");
names("SelectionType", "REPLACE EXTEND DIMINISH INTERSECT");
names("StrokeLocation", "INSIDE CENTER OUTSIDE");
names("AnchorPosition", "TOPLEFT TOPCENTER TOPRIGHT MIDDLELEFT MIDDLECENTER MIDDLERIGHT BOTTOMLEFT BOTTOMCENTER BOTTOMRIGHT");
names("ResampleMethod", "NONE NEARESTNEIGHBOR BILINEAR BICUBIC BICUBICSHARPER BICUBICSMOOTHER BICUBICAUTOMATIC AUTOMATIC PRESERVEDETAILS DEEPUPSCALE");
names("Direction", "HORIZONTAL VERTICAL");
names("TrimType", "TRANSPARENT TOPLEFT BOTTOMRIGHT");
names("NewDocumentMode", "GRAYSCALE RGB CMYK LAB BITMAP", [1, 3, 4, 9, 0]);
names("DocumentMode", "GRAYSCALE RGB CMYK LAB BITMAP INDEXEDCOLOR MULTICHANNEL DUOTONE", [1, 3, 4, 9, 0, 2, 7, 8]);
names("ChangeMode", "GRAYSCALE RGB CMYK LAB BITMAP INDEXEDCOLOR", [1, 3, 4, 9, 0, 2]);
names("DocumentFill", "WHITE BACKGROUNDCOLOR TRANSPARENT");
names("BitsPerChannelType", "ONE EIGHT SIXTEEN THIRTYTWO", [1, 8, 16, 32]);
names("Justification", "LEFT CENTER RIGHT LEFTJUSTIFIED CENTERJUSTIFIED RIGHTJUSTIFIED FULLYJUSTIFIED");
names("TextType", "POINTTEXT PARAGRAPHTEXT");
names("AntiAlias", "NONE SHARP CRISP STRONG SMOOTH");
names("Extension", "NONE LOWERCASE UPPERCASE");
names("ExportType", "ILLUSTRATORPATHS SAVEFORWEB");
names("SaveDocumentType", "PHOTOSHOP JPEG PNG TIFF BMP COMPUSERVEGIF TARGA PHOTOSHOPPDF", ["psd", "jpg", "png", "tif", "bmp", "gif", "tga", "pdf"]);
names("MatteType", "NONE WHITE BLACK BACKGROUND FOREGROUND NETSCAPE SEMIGRAY");
names("FormatOptions", "STANDARDBASELINE OPTIMIZEDBASELINE PROGRESSIVE");
names("TIFFEncoding", "NONE JPEG TIFFLZW TIFFZIP");
names("RasterizeType", "ENTIRELAYER FILLCONTENT LAYERCLIPPINGPATH LINKEDLAYERS SHAPE TEXTCONTENTS");
names("NoiseDistribution", "UNIFORM GAUSSIAN");
names("RadialBlurMethod", "SPIN ZOOM");
names("RadialBlurQuality", "DRAFT GOOD BEST");
names("OffsetUndefinedAreas", "SETTOBACKGROUND REPEATEDGEPIXELS WRAPAROUND");
names("PolarConversionType", "RECTANGULARTOPOLAR POLARTORECTANGULAR");
names("Case", "NORMAL ALLCAPS SMALLCAPS");
names("PurgeTarget", "UNDOCACHES HISTORYCACHES CLIPBOARDCACHE ALLCACHES");
names("Intent", "PERCEPTUAL SATURATION RELATIVECOLORIMETRIC ABSOLUTECOLORIMETRIC");
names("ColorProfile", "NONE WORKING CUSTOM");
names("ChannelType", "COMPONENT MASKEDAREA SELECTEDAREA SPOTCOLOR");

function no(what) { throw new Error(what + " isn't available in PhotoEditorPlus scripts."); }
function val(e, def) { return e === undefined || e === null ? def : e.value; }

// ---------------------------------------------------------------- measures
var UNIT = { px: "px", pixel: "px", pixels: "px", "in": "in", inch: "in", inches: "in", cm: "cm", mm: "mm", pt: "pt", point: "pt", points: "pt", pc: "pica", pica: "pica", picas: "pica", "%": "%", percent: "%" };
function perUnit(u, dpi) { return u === "in" ? dpi : u === "cm" ? dpi / 2.54 : u === "mm" ? dpi / 25.4 : u === "pt" ? dpi / 72 : u === "pica" ? dpi / 6 : 1; }
function currentDpi() { var id = host.active(); return id ? host.doc(id).dpi : 72; }
function UnitValue(v, unit) {
    if (!(this instanceof UnitValue)) return new UnitValue(v, unit);
    if (typeof v === "string") {
        var m = /^\s*(-?[\d.]+)\s*([a-z%]*)\s*$/i.exec(v);
        if (!m) throw new Error("Not a measure: " + v);
        unit = m[2] || unit;
        v = parseFloat(m[1]);
    }
    if (v instanceof UnitValue) { unit = unit || v.type; v = v.value; }
    this.value = Number(v);
    this.type = UNIT[String(unit || "px").toLowerCase()] || "px";
}
UnitValue.prototype = {
    constructor: UnitValue, typename: "UnitValue",
    as: function (u) { u = UNIT[String(u).toLowerCase()] || "px"; var d = currentDpi(); return this.value * perUnit(this.type, d) / perUnit(u, d); },
    convert: function (u) { this.value = this.as(u); this.type = UNIT[String(u).toLowerCase()] || "px"; return true; },
    valueOf: function () { return this.value; },
    toString: function () { return this.value + " " + this.type; }
};
G.UnitValue = UnitValue;
function ruler() { return prefs.rulerUnits.value; }
// A number (in ruler units), "12 cm" or a UnitValue as pixels.
function px(v, whole) {
    if (v === undefined || v === null) return undefined;
    if (typeof v === "string") v = new UnitValue(v, ruler());
    if (v instanceof UnitValue) return v.type === "%" && whole !== undefined ? whole * v.value / 100 : v.as("px");
    var u = ruler();
    return u === "%" && whole !== undefined ? whole * v / 100 : Number(v) * perUnit(u, currentDpi());
}
function measure(p) { var u = ruler(); return new UnitValue(u === "%" ? p : p / perUnit(u, currentDpi()), u === "%" ? "px" : u); }

// ---------------------------------------------------------------- colours
function clamp(v, a, b) { return Math.min(b, Math.max(a, v)); }
function hex2(v) { v = Math.round(clamp(v, 0, 255)).toString(16).toUpperCase(); return v.length < 2 ? "0" + v : v; }
function SolidColor(hex) {
    var c = { r: 0, g: 0, b: 0 };
    function set(h) { h = String(h).replace("#", ""); c.r = parseInt(h.substr(0, 2), 16) || 0; c.g = parseInt(h.substr(2, 2), 16) || 0; c.b = parseInt(h.substr(4, 2), 16) || 0; }
    if (hex) set(hex);
    function part(o, k, get, put) { Object.defineProperty(o, k, { get: get, set: put, enumerable: true }); }
    var rgb = { typename: "RGBColor" };
    part(rgb, "red", function () { return c.r; }, function (v) { c.r = clamp(Number(v), 0, 255); });
    part(rgb, "green", function () { return c.g; }, function (v) { c.g = clamp(Number(v), 0, 255); });
    part(rgb, "blue", function () { return c.b; }, function (v) { c.b = clamp(Number(v), 0, 255); });
    part(rgb, "hexValue", function () { return hex2(c.r) + hex2(c.g) + hex2(c.b); }, set);
    var hsb = { typename: "HSBColor" };
    function toHsb() {
        var r = c.r / 255, g = c.g / 255, b = c.b / 255, mx = Math.max(r, g, b), d = mx - Math.min(r, g, b), h = 0;
        if (d) h = mx === r ? ((g - b) / d + 6) % 6 : mx === g ? (b - r) / d + 2 : (r - g) / d + 4;
        return [h * 60, mx ? d / mx * 100 : 0, mx * 100];
    }
    function fromHsb(h, s, v) {
        h = ((h % 360) + 360) % 360 / 60; s = clamp(s, 0, 100) / 100; v = clamp(v, 0, 100) / 100;
        var f = function (n) { var k = (n + h) % 6; return 255 * (v - v * s * Math.max(0, Math.min(k, 4 - k, 1))); };
        c.r = f(5); c.g = f(3); c.b = f(1);
    }
    var keep = null; // hue and saturation survive black and grey while a script sets one after the other
    ["hue", "saturation", "brightness"].forEach(function (k, i) {
        part(hsb, k, function () { return (keep || toHsb())[i]; }, function (v) { keep = keep || toHsb(); keep[i] = Number(v); fromHsb(keep[0], keep[1], keep[2]); });
    });
    var cmyk = { typename: "CMYKColor" }, ink = null;
    function toCmyk() { var k = 1 - Math.max(c.r, c.g, c.b) / 255; var f = function (v) { return k >= 1 ? 0 : (1 - v / 255 - k) / (1 - k) * 100; }; return [f(c.r), f(c.g), f(c.b), k * 100]; }
    ["cyan", "magenta", "yellow", "black"].forEach(function (n, i) {
        part(cmyk, n, function () { return (ink || toCmyk())[i]; }, function (v) {
            ink = ink || toCmyk(); ink[i] = clamp(Number(v), 0, 100);
            var k = 1 - ink[3] / 100; c.r = 255 * (1 - ink[0] / 100) * k; c.g = 255 * (1 - ink[1] / 100) * k; c.b = 255 * (1 - ink[2] / 100) * k;
        });
    });
    var gray = { typename: "GrayColor" };
    part(gray, "gray", function () { return 100 - (0.299 * c.r + 0.587 * c.g + 0.114 * c.b) / 2.55; }, function (v) { c.r = c.g = c.b = 255 - 2.55 * clamp(Number(v), 0, 100); });
    var self = this;
    this.typename = "SolidColor";
    function whole(k, o) { part(self, k, function () { return o; }, function (v) { set(new Copy(v).hex); }); }
    function Copy(v) { this.hex = v.hexValue !== undefined ? v.hexValue : "000000"; }
    whole("rgb", rgb); whole("hsb", hsb); whole("cmyk", cmyk); whole("gray", gray);
    this.isEqual = function (o) { return o.rgb.hexValue === rgb.hexValue; };
}
G.SolidColor = SolidColor;
G.RGBColor = function () { return new SolidColor().rgb; };
G.CMYKColor = function () { return new SolidColor().cmyk; };
G.HSBColor = function () { return new SolidColor().hsb; };
G.GrayColor = function () { return new SolidColor().gray; };
function hexOf(c) {
    if (c === undefined || c === null) return host.color(true);
    if (c instanceof Array) return hex2(c[0]) + hex2(c[1]) + hex2(c[2]);
    if (c.rgb) return c.rgb.hexValue;
    if (c.hexValue) return c.hexValue;
    throw new Error("A SolidColor was expected.");
}

// ---------------------------------------------------------------- files
function native(p) { return decodeURI(String(p)); }
function FileSystemItem() {}
function base(proto) {
    proto.toString = function () { return this.fullName; };
    Object.defineProperties(proto, {
        fsName: { get: function () { return host.fileInfo(this._path).native; } },
        fullName: { get: function () { return encodeURI(this._path); } },
        absoluteURI: { get: function () { return encodeURI(this._path); } },
        name: { get: function () { return encodeURI(host.fileInfo(this._path).name); } },
        displayName: { get: function () { return host.fileInfo(this._path).name; } },
        path: { get: function () { return encodeURI(host.fileInfo(this._path).folder); } },
        parent: { get: function () { return new Folder(host.fileInfo(this._path).folder); } },
        exists: { get: function () { var i = host.fileInfo(this._path); return this instanceof Folder ? i.isFolder : i.isFile; } },
        modified: { get: function () { return new Date(host.fileInfo(this._path).time); } },
        created: { get: function () { return new Date(host.fileInfo(this._path).time); } },
        alias: { get: function () { return false; } }
    });
    proto.rename = function (n) { var to = host.fileInfo(this._path).folder + "/" + native(n); var ok = host.renameFile(this._path, to); if (ok) this._path = to; return ok; };
}
function File(p) {
    if (!(this instanceof File)) return new File(p);
    this._path = host.fullPath(native(p instanceof File ? p._path : p === undefined ? "" : p));
    this._text = null; this._at = 0; this._mode = ""; this.encoding = "UTF-8"; this.lineFeed = "Windows"; this.error = "";
}
base(File.prototype);
File.prototype.typename = "File";
Object.defineProperties(File.prototype, {
    length: { get: function () { return host.fileInfo(this._path).size; } },
    eof: { get: function () { return this._text === null || this._at >= this._text.length; } }
});
File.prototype.open = function (mode) {
    this._mode = String(mode || "r").charAt(0).toLowerCase(); this._at = 0;
    if (this._mode === "w") { this._text = ""; return host.writeFile(this._path, ""); }
    var t = host.readFile(this._path);
    if (t === undefined || t === null) { if (this._mode === "r") { this.error = "File not found"; return false; } t = ""; }
    this._text = t;
    if (this._mode === "a") this._at = t.length;
    return true;
};
File.prototype.close = function () { if (this._mode && this._mode !== "r") host.writeFile(this._path, this._text); this._mode = ""; this._text = null; return true; };
File.prototype.read = function (n) { if (this._text === null) return ""; var s = n === undefined ? this._text.substr(this._at) : this._text.substr(this._at, n); this._at += s.length; return s; };
File.prototype.readln = function () {
    if (this.eof) return "";
    var e = this._text.indexOf("\n", this._at), s = e < 0 ? this._text.substr(this._at) : this._text.substring(this._at, e);
    this._at = e < 0 ? this._text.length : e + 1;
    return s.replace(/\r$/, "");
};
File.prototype.write = function () { if (this._text === null || this._mode === "r") return false; for (var i = 0; i < arguments.length; ++i) this._text += arguments[i]; this._at = this._text.length; return true; };
File.prototype.writeln = function () { var a = Array.prototype.slice.call(arguments); a.push("\n"); return this.write.apply(this, a); };
File.prototype.seek = function (n) { this._at = n; return true; };
File.prototype.tell = function () { return this._at; };
File.prototype.remove = function () { return host.removeFile(this._path); };
File.prototype.copy = function (to) { return host.copyFile(this._path, host.fullPath(native(to instanceof File ? to._path : to))); };
File.prototype.execute = function () { return no("Starting other programs"); };
File.prototype.openDlg = function (t, f) { return File.openDialog(t, f); };
File.prototype.saveDlg = function (t, f) { return File.saveDialog(t, f, this._path); };
File.openDialog = function (title, filter, multi) { var r = host.askFiles(String(title || "Open"), String(filter || ""), !!multi); return !r.length ? null : multi ? r.map(function (p) { return new File(encodeURI(p)); }) : new File(encodeURI(r[0])); };
File.saveDialog = function (title, filter, start) { var r = host.askSave(String(title || "Save"), String(start || "")); return r ? new File(encodeURI(r)) : null; };
File.decode = decodeURI; File.encode = encodeURI;
G.File = File;
function Folder(p) {
    if (!(this instanceof Folder)) return new Folder(p);
    this._path = host.fullPath(native(p instanceof Folder ? p._path : p === undefined ? "" : p));
}
base(Folder.prototype);
Folder.prototype.typename = "Folder";
Folder.prototype.create = function () { return host.makeFolder(this._path); };
Folder.prototype.remove = function () { return host.removeFolder(this._path); };
Folder.prototype.execute = function () { return no("Starting other programs"); };
Folder.prototype.getFiles = function (mask) {
    var test = typeof mask === "function" ? mask : null, rx = null;
    if (mask instanceof RegExp) rx = mask;
    else if (typeof mask === "string") rx = new RegExp("^" + mask.replace(/[.+^${}()|[\]\\]/g, "\\$&").replace(/\*/g, ".*").replace(/\?/g, ".") + "$", "i");
    return host.listFolder(this._path).filter(function (e) { return !rx || rx.test(e.name); })
        .map(function (e) { return e.isFolder ? new Folder(encodeURI(e.path)) : new File(encodeURI(e.path)); })
        .filter(function (f) { return !test || test(f); });
};
Folder.prototype.selectDlg = function (t) { return Folder.selectDialog(t, this); };
Folder.selectDialog = function (title, start) { var r = host.askFolder(String(title || "Choose a Folder"), start ? native(start) : ""); return r ? new Folder(encodeURI(r)) : null; };
["desktop", "myDocuments", "temp", "userData", "current", "startup"].forEach(function (k) {
    Object.defineProperty(Folder, k, { get: function () { return new Folder(encodeURI(host.place(k))); } });
});
Folder.fs = "Windows"; Folder.decode = decodeURI; Folder.encode = encodeURI;
G.Folder = Folder;
function pathOf(f) { return f instanceof File || f instanceof Folder ? f._path : host.fullPath(native(f)); }

// ---------------------------------------------------------------- lists
function collection(items, type, extra) {
    items.typename = type;
    items.getByName = function (n) { for (var i = 0; i < items.length; ++i) if (items[i].name === n) return items[i]; throw new Error("There is no \"" + n + "\" in " + type + "."); };
    for (var k in extra || {}) items[k] = extra[k];
    ["typename", "getByName"].concat(Object.keys(extra || {})).forEach(function (k) { Object.defineProperty(items, k, { enumerable: false }); });
    return items;
}

// ---------------------------------------------------------------- layers
function Layer(doc, id) { this._doc = doc; this._id = id; }
function info(l) { return host.layer(l._doc._id, l._id); }
function change(l, k, v) { host.setLayer(l._doc._id, l._id, k, v); }
function op(l, name, args) { return host.layerOp(l._doc._id, l._id, name, args || {}); }
function prop(proto, k, get, set) { Object.defineProperty(proto, k, { get: get, set: set, enumerable: true, configurable: true }); }
function wrap(doc, id) { if (!id) return null; var i = host.layer(doc._id, id); return i.group ? new LayerSet(doc, id) : new ArtLayer(doc, id); }
function rect4(r) { return [measure(r[0]), measure(r[1]), measure(r[2]), measure(r[3])]; }

prop(Layer.prototype, "name", function () { return info(this).name; }, function (v) { change(this, "name", String(v)); });
prop(Layer.prototype, "id", function () { return Number(this._id); });
prop(Layer.prototype, "itemIndex", function () { return info(this).index + 1; });
prop(Layer.prototype, "opacity", function () { return info(this).opacity; }, function (v) { change(this, "opacity", Number(v)); });
prop(Layer.prototype, "fillOpacity", function () { return info(this).fillOpacity; }, function (v) { change(this, "fillOpacity", Number(v)); });
prop(Layer.prototype, "visible", function () { return info(this).visible; }, function (v) { change(this, "visible", !!v); });
prop(Layer.prototype, "allLocked", function () { return info(this).locked; }, function (v) { change(this, "locked", !!v); });
prop(Layer.prototype, "grouped", function () { return info(this).clipped; }, function (v) { change(this, "clipped", !!v); });
prop(Layer.prototype, "isBackgroundLayer", function () { return info(this).background; }, function (v) { change(this, "background", !!v); });
prop(Layer.prototype, "blendMode", function () { var b = info(this).blend; for (var k in BM) if (BM[k].value === b) return BM[k]; return BM.NORMAL; }, function (v) { change(this, "blend", v.value); });
prop(Layer.prototype, "bounds", function () { return rect4(info(this).bounds); });
prop(Layer.prototype, "boundsNoEffects", function () { return rect4(info(this).bounds); });
prop(Layer.prototype, "parent", function () { var p = info(this).parent; return p ? new LayerSet(this._doc, p) : this._doc; });
Layer.prototype.remove = function () { op(this, "remove"); };
Layer.prototype.duplicate = function (to, where) {
    var target = to instanceof Document ? to : this._doc;
    var id = op(this, "duplicate", { toDoc: target._id });
    var l = wrap(target, id);
    if (to instanceof Layer) l.move(to, where || ElementPlacement.PLACEBEFORE);
    return l;
};
Layer.prototype.move = function (to, where) {
    var doc = to instanceof Document;
    op(this, "move", { to: doc ? "" : to._id, where: where ? where.name : doc ? "PLACEATBEGINNING" : "PLACEBEFORE" });
};
Layer.prototype.translate = function (x, y) { op(this, "translate", { x: px(x || 0), y: px(y || 0) }); };
Layer.prototype.resize = function (w, h, anchor) { op(this, "resize", { w: w === undefined ? 100 : Number(w), h: h === undefined ? 100 : Number(h), anchor: val(anchor, 4) }); };
Layer.prototype.rotate = function (a, anchor) { op(this, "rotate", { angle: Number(a), anchor: val(anchor, 4) }); };
Layer.prototype.link = function () { no("Linking layers"); };
Layer.prototype.merge = function () { return wrap(this._doc, op(this, "merge")); };

function ArtLayer(doc, id) { Layer.call(this, doc, id); }
ArtLayer.prototype = Object.create(Layer.prototype);
ArtLayer.prototype.constructor = ArtLayer;
ArtLayer.prototype.typename = "ArtLayer";
G.ArtLayer = ArtLayer;
prop(ArtLayer.prototype, "kind", function () { return LayerKind[info(this).kind] || LayerKind.NORMAL; }, function (v) {
    if (v === LayerKind.TEXT) op(this, "makeText"); else if (v !== this.kind) no("Changing a layer into " + v);
});
prop(ArtLayer.prototype, "textItem", function () { if (this.kind !== LayerKind.TEXT) throw new Error("\"" + this.name + "\" is not a type layer."); return new TextItem(this); });
ArtLayer.prototype.rasterize = function () { op(this, "rasterize"); };
ArtLayer.prototype.copy = function (merged) { op(this, "copy", { merged: !!merged }); };
ArtLayer.prototype.cut = function () { op(this, "cut"); };
ArtLayer.prototype.clear = function () { op(this, "clear"); };
function adjust(name, kind, make) { ArtLayer.prototype[name] = function () { op(this, "adjust", { kind: kind, params: make ? make.apply(this, arguments) : {} }); }; }
function filter(name, id, make) { ArtLayer.prototype[name] = function () { op(this, "filter", { id: id, params: make ? make.apply(this, arguments) : {} }); }; }
adjust("invert", "invert"); adjust("desaturate", "desaturate"); adjust("equalize", "equalize");
adjust("posterize", "posterize", function (n) { return { levels: Math.round(n) }; });
adjust("threshold", "threshold", function (n) { return { level: Math.round(n) }; });
adjust("adjustBrightnessContrast", "brightnessContrast", function (b, c) { return { brightness: Math.round(b || 0), contrast: Math.round(c || 0) }; });
adjust("adjustLevels", "levels", function (a, b, g, c, d) { return { rgb: [a, b, g, c, d] }; });
adjust("adjustCurves", "curves", function (pts) { return { rgb: pts.reduce(function (o, p) { return o.concat([Number(p[0]), Number(p[1])]); }, []) }; });
adjust("adjustColorBalance", "colorBalance", function (s, m, h, keep) { return { shadows: s || [0, 0, 0], midtones: m || [0, 0, 0], highlights: h || [0, 0, 0], preserveLuminosity: keep !== false }; });
adjust("photoFilter", "photoFilter", function (c, d, keep) { return { color: "#" + hexOf(c), density: d === undefined ? 25 : d, preserveLuminosity: keep !== false }; });
adjust("mixChannels", "channelMixer", function (m, mono) { return mono ? { red: m[0], green: m[0], blue: m[0], monochrome: true } : { red: m[0], green: m[1], blue: m[2], monochrome: false }; });
["autoLevels", "autoContrast", "autoColor"].forEach(function (n, i) { ArtLayer.prototype[n] = function () { op(this, "auto", { which: i }); }; });
filter("applyGaussianBlur", "gaussianBlur", function (r) { return { radius: px(r) }; });
filter("applyMotionBlur", "motionBlur", function (a, r) { return { angle: a, distance: Math.round(r) }; });
filter("applyRadialBlur", "radialBlur", function (a, m) { return { amount: a, method: val(m, 0) }; });
filter("applySmartBlur", "smartBlur", function (r, t) { return { radius: r, threshold: t }; });
filter("applyAverage", "average"); filter("applyBlur", "blur"); filter("applyBlurMore", "blurMore");
filter("applySharpen", "sharpen"); filter("applySharpenMore", "sharpenMore"); filter("applySharpenEdges", "sharpenEdges");
filter("applyUnSharpMask", "unsharpMask", function (a, r, t) { return { amount: a, radius: r, threshold: t }; });
filter("applyHighPass", "highPass", function (r) { return { radius: r }; });
filter("applyMedianNoise", "median", function (r) { return { radius: Math.round(r) }; });
filter("applyDustAndScratches", "dustScratches", function (r, t) { return { radius: Math.round(r), threshold: t }; });
filter("applyDespeckle", "despeckle");
filter("applyAddNoise", "addNoise", function (a, d, m) { return { amount: a, distribution: val(d, 1), mono: !!m }; });
filter("applyMaximum", "maximum", function (r) { return { radius: Math.round(r) }; });
filter("applyMinimum", "minimum", function (r) { return { radius: Math.round(r) }; });
filter("applyOffset", "offset", function (h, v) { return { h: Math.round(px(h)), v: Math.round(px(v)) }; });
filter("applyPinch", "pinch", function (a) { return { amount: a }; });
filter("applyTwirl", "twirl", function (a) { return { angle: a }; });
filter("applySpherize", "spherize", function (a) { return { amount: a }; });
filter("applyPolarCoordinates", "polar", function (c) { return { mode: val(c, 0) }; });
filter("applyClouds", "clouds"); filter("applyDifferenceClouds", "differenceClouds");
// Every other filter by its id, with its settings as { name: value }.
ArtLayer.prototype.applyFilter = function (id, params) { op(this, "filter", { id: String(id), params: params || {} }); };

function LayerSet(doc, id) { Layer.call(this, doc, id); }
LayerSet.prototype = Object.create(Layer.prototype);
LayerSet.prototype.constructor = LayerSet;
LayerSet.prototype.typename = "LayerSet";
G.LayerSet = LayerSet;
function lists(proto, docOf, idOf) {
    function get(self, want) {
        var doc = docOf(self), all = host.children(doc._id, idOf(self)).map(function (id) { return wrap(doc, id); });
        if (want) all = all.filter(function (l) { return l instanceof want; });
        var extra = { removeAll: function () { all.slice().forEach(function (l) { l.remove(); }); } };
        if (want !== null) extra.add = function () { return wrap(doc, host.addLayer(doc._id, idOf(self), want === LayerSet)); };
        return collection(all, want === LayerSet ? "LayerSets" : want ? "ArtLayers" : "Layers", extra);
    }
    prop(proto, "layers", function () { return get(this, null); });
    prop(proto, "artLayers", function () { return get(this, ArtLayer); });
    prop(proto, "layerSets", function () { return get(this, LayerSet); });
}
lists(LayerSet.prototype, function (s) { return s._doc; }, function (s) { return s._id; });

function TextItem(layer) { this._l = layer; this.typename = "TextItem"; }
function text(k, get, set) {
    prop(TextItem.prototype, k, function () { var t = info(this._l).text; return get ? get(t[k], t) : t[k]; }, function (v) { op(this._l, "text", { key: k, value: set ? set(v) : v }); });
}
text("contents", function (s) { return s.replace(/\n/g, "\r"); }, function (s) { return String(s).replace(/\r\n?/g, "\n"); });
text("size", function (v) { return new UnitValue(v, "pt"); }, function (v) { return v instanceof UnitValue ? v.as("pt") : typeof v === "string" ? new UnitValue(v, "pt").as("pt") : prefs.typeUnits === TypeUnits.PIXELS ? v * 72 / currentDpi() : Number(v); });
text("font"); text("tracking"); text("fauxBold"); text("fauxItalic"); text("useAutoLeading");
text("leading", function (v) { return new UnitValue(v, "pt"); }, function (v) { return v instanceof UnitValue ? v.as("pt") : Number(v); });
text("horizontalScale"); text("verticalScale");
text("color", function (h) { return new SolidColor(h); }, hexOf);
text("justification", function (i) { return Justification[Object.keys(Justification)[i]]; }, function (v) { return v.value; });
text("position", function (p) { return [measure(p[0]), measure(p[1])]; }, function (p) { return [px(p[0]), px(p[1])]; });
text("kind", function (b) { return b ? TextType.PARAGRAPHTEXT : TextType.POINTTEXT; }, function (v) { return v === TextType.PARAGRAPHTEXT; });
text("width", measure, function (v) { return px(v); });
text("height", measure, function (v) { return px(v); });
text("direction", function (v) { return v ? Direction.VERTICAL : Direction.HORIZONTAL; }, function (v) { return v === Direction.VERTICAL; });
text("capitalization", function (i) { return Case[Object.keys(Case)[i]]; }, function (v) { return v.value; });
prop(TextItem.prototype, "antiAliasMethod", function () { return AntiAlias.CRISP; }, function () {});

// ---------------------------------------------------------------- selection
function Selection(doc) { this._doc = doc; this.typename = "Selection"; }
function sel(name, args) { return function () { host.selectionOp(this._doc._id, name, args ? args.apply(this, arguments) : {}); }; }
Selection.prototype.select = sel("polygon", function (pts, type, feather, aa) {
    return { points: pts.map(function (p) { return [px(p[0]), px(p[1])]; }), mode: val(type, 0), feather: feather ? px(feather) : 0, antiAlias: aa !== false };
});
Selection.prototype.selectAll = sel("all");
Selection.prototype.deselect = sel("none");
Selection.prototype.invert = sel("invert");
Selection.prototype.expand = sel("expand", function (v) { return { by: px(v) }; });
Selection.prototype.contract = sel("contract", function (v) { return { by: px(v) }; });
Selection.prototype.feather = sel("feather", function (v) { return { by: px(v) }; });
Selection.prototype.smooth = sel("smooth", function (v) { return { by: Number(v) }; });
Selection.prototype.selectBorder = sel("border", function (v) { return { by: px(v) }; });
Selection.prototype.grow = sel("grow", function (t) { return { tolerance: t }; });
Selection.prototype.similar = sel("similar", function (t) { return { tolerance: t }; });
Selection.prototype.translateBoundary = sel("shift", function (x, y) { return { x: px(x || 0), y: px(y || 0) }; });
Selection.prototype.fill = sel("fill", function (c, mode, opacity) { return { color: hexOf(c), mode: val(mode, 1), opacity: opacity === undefined ? 100 : opacity }; });
Selection.prototype.stroke = sel("stroke", function (c, w, where, mode, opacity) { return { color: hexOf(c), width: px(w === undefined ? new UnitValue(1, "px") : w), where: val(where, 0), mode: val(mode, 1), opacity: opacity === undefined ? 100 : opacity }; });
Selection.prototype.clear = sel("clear");
Selection.prototype.copy = sel("copy", function (merged) { return { merged: !!merged }; });
Selection.prototype.cut = sel("cut");
["store", "load", "resize", "rotate", "translate", "makeWorkPath", "resizeBoundary", "rotateBoundary"].forEach(function (k) { Selection.prototype[k] = function () { no("selection." + k); }; });
prop(Selection.prototype, "bounds", function () { var r = host.doc(this._doc._id).selection; if (!r.length) throw new Error("Nothing is selected."); return rect4(r); });
prop(Selection.prototype, "solid", function () { return false; });

// ---------------------------------------------------------------- documents
function Document(id) { this._id = id; }
G.Document = Document;
Document.prototype.typename = "Document";
function dinfo(d) { var i = host.doc(d._id); if (!i.ok) throw new Error("This document is closed."); return i; }
function dop(d, name, args) { return host.docOp(d._id, name, args || {}); }
prop(Document.prototype, "id", function () { return this._id; });
prop(Document.prototype, "name", function () { return dinfo(this).name; });
prop(Document.prototype, "fullName", function () { var p = dinfo(this).path; if (!p) throw new Error("The document has not been saved yet."); return new File(encodeURI(p)); });
prop(Document.prototype, "path", function () { return this.fullName.parent; });
prop(Document.prototype, "saved", function () { return dinfo(this).saved; }, function (v) { dop(this, "saved", { on: !!v }); });
prop(Document.prototype, "width", function () { return measure(dinfo(this).width); });
prop(Document.prototype, "height", function () { return measure(dinfo(this).height); });
prop(Document.prototype, "resolution", function () { return dinfo(this).dpi; });
prop(Document.prototype, "mode", function () { var m = dinfo(this).mode; for (var k in DocumentMode) if (DocumentMode[k].value === m) return DocumentMode[k]; return DocumentMode.RGB; });
prop(Document.prototype, "bitsPerChannel", function () { var b = dinfo(this).bits; return b === 32 ? BitsPerChannelType.THIRTYTWO : b === 16 ? BitsPerChannelType.SIXTEEN : BitsPerChannelType.EIGHT; }, function (v) { dop(this, "bits", { bits: v.value }); });
prop(Document.prototype, "parent", function () { return app; });
prop(Document.prototype, "selection", function () { return new Selection(this); });
prop(Document.prototype, "activeLayer", function () { return wrap(this, dinfo(this).active); }, function (l) { dop(this, "activeLayer", { id: l._id }); });
prop(Document.prototype, "backgroundLayer", function () { var all = this.layers, l = all[all.length - 1]; if (!l || !l.isBackgroundLayer) throw new Error("There is no Background layer."); return l; });
prop(Document.prototype, "guides", function () {
    var d = this;
    return collection(dinfo(this).guides.map(function (g) { return { typename: "Guide", direction: g[0] ? Direction.VERTICAL : Direction.HORIZONTAL, coordinate: measure(g[1]) }; }), "Guides", {
        add: function (dir, at) { dop(d, "guide", { vertical: dir === Direction.VERTICAL, at: px(at) }); }
    });
});
prop(Document.prototype, "historyStates", function () { var d = this; return collection(dinfo(this).history.map(function (n, i) { return { typename: "HistoryState", name: n, _index: i }; }), "HistoryStates"); });
prop(Document.prototype, "activeHistoryState", function () { return this.historyStates[dinfo(this).historyIndex]; }, function (s) { dop(this, "history", { index: s._index }); });
lists(Document.prototype, function (d) { return d; }, function () { return ""; });
Document.prototype.save = function () { dop(this, "save"); };
function extensionOf(o) { return !o ? "" : o._ext || ""; }
function saveArgs(d, file, o, asCopy, ext) {
    var p = pathOf(file), e = extensionOf(o);
    if (e && !new RegExp("\\.(" + (e === "jpg" ? "jpe?g" : e === "tif" ? "tiff?" : e === "psd" ? "ps[db]" : e) + ")$", "i").test(p)) p += "." + (val(ext, 1) === 2 ? e.toUpperCase() : e);
    var q = 90;
    if (o && o.quality !== undefined) q = o._scale ? Math.round(clamp(o.quality, 0, 12) * 100 / 12) : clamp(o.quality, 1, 100);
    return { path: p, quality: Math.max(1, q), copy: !!asCopy };
}
Document.prototype.saveAs = function (file, options, asCopy, ext) { dop(this, "saveAs", saveArgs(this, file, options, asCopy, ext)); };
Document.prototype.exportDocument = function (file, type, options) {
    if (type === ExportType.ILLUSTRATORPATHS) no("Exporting paths");
    var o = options || new ExportOptionsSaveForWeb();
    o._ext = o.format ? { PNG: "png", JPEG: "jpg", COMPUSERVEGIF: "gif" }[o.format.name] || "png" : "";
    dop(this, "saveAs", saveArgs(this, file, o, true));
};
Document.prototype.close = function (how) { dop(this, "close", { how: val(how, 2) }); };
Document.prototype.duplicate = function (name, merged) { return new Document(dop(this, "duplicate", { name: name === undefined ? "" : String(name), merged: !!merged })); };
Document.prototype.flatten = function () { dop(this, "flatten"); };
Document.prototype.mergeVisibleLayers = function () { dop(this, "mergeVisible"); };
Document.prototype.resizeImage = function (w, h, res, method) {
    var i = dinfo(this), W = px(w, i.width), H = px(h, i.height);
    if (W === undefined && H === undefined) W = i.width;
    if (W === undefined) W = i.width * H / i.height;
    if (H === undefined) H = i.height * W / i.width;
    dop(this, "imageSize", { w: Math.round(W), h: Math.round(H), dpi: Number(res || 0), method: val(method, 7) });
};
Document.prototype.resizeCanvas = function (w, h, anchor) { var i = dinfo(this); dop(this, "canvasSize", { w: Math.round(w === undefined ? i.width : px(w, i.width)), h: Math.round(h === undefined ? i.height : px(h, i.height)), anchor: val(anchor, 4) }); };
Document.prototype.crop = function (b, angle) { dop(this, "crop", { l: px(b[0]), t: px(b[1]), r: px(b[2]), b: px(b[3]), angle: Number(angle || 0) }); };
Document.prototype.trim = function (type, t, l, b, r) { dop(this, "trim", { type: val(type, 0), top: t !== false, left: l !== false, bottom: b !== false, right: r !== false }); };
Document.prototype.revealAll = function () { dop(this, "revealAll"); };
Document.prototype.rotateCanvas = function (a) { dop(this, "rotate", { angle: Number(a) }); };
Document.prototype.flipCanvas = function (d) { dop(this, "flip", { horizontal: d === Direction.HORIZONTAL }); };
Document.prototype.changeMode = function (m) { dop(this, "mode", { mode: m.value }); };
Document.prototype.paste = function (into) { return wrap(this, dop(this, "paste", { into: !!into })); };
Document.prototype.suspendHistory = function (name, code) { dop(this, "suspend", { name: String(name) }); try { return (0, eval)(code); } finally { dop(this, "resume", {}); } };
["convertProfile", "print", "importAnnotations", "rasterizeAllLayers", "splitChannels", "autoCount"].forEach(function (k) { Document.prototype[k] = function () { no("document." + k); }; });

function options(name, ext, scale, defaults) {
    G[name] = function () { for (var k in defaults) this[k] = defaults[k]; Object.defineProperties(this, { _ext: { value: ext, writable: true }, _scale: { value: scale } }); this.typename = name; };
}
options("JPEGSaveOptions", "jpg", 12, { quality: 10 });
options("PhotoshopSaveOptions", "psd", 0, {});
options("PNGSaveOptions", "png", 0, {});
options("TiffSaveOptions", "tif", 0, {});
options("BMPSaveOptions", "bmp", 0, {});
options("GIFSaveOptions", "gif", 0, {});
options("TargaSaveOptions", "tga", 0, {});
options("PDFSaveOptions", "pdf", 0, {});
options("ExportOptionsSaveForWeb", "", 0, { format: SaveDocumentType.COMPUSERVEGIF, quality: 60 });

// ---------------------------------------------------------------- program
prefs.rulerUnits = Units.PIXELS;
prefs.typeUnits = TypeUnits.POINTS;
app = { typename: "Application", name: "PhotoEditorPlus", version: "24.0.0", build: host.version(), locale: "en_US", preferences: prefs, displayDialogs: DialogModes.NO, path: new Folder(encodeURI(host.place("startup"))) };
prop(app, "documents", function () {
    return collection(host.documents().map(function (id) { return new Document(id); }), "Documents", {
        add: function (w, h, res, name, mode, fill, ratio, bits) {
            var d = Number(res || 72), at = function (v, def) { return v === undefined ? def : v instanceof UnitValue ? v.value * perUnit(v.type, d) : typeof v === "string" ? at(new UnitValue(v, ruler()), def) : v * perUnit(ruler(), d); };
            return new Document(host.newDocument({ w: Math.round(at(w, 504)), h: Math.round(at(h, 360)), dpi: d, name: name ? String(name) : "", mode: val(mode, 3), fill: val(fill, 0), bits: val(bits, 8) }));
        }
    });
});
prop(app, "activeDocument", function () { var id = host.active(); if (!id) throw new Error("No document is open."); return new Document(id); }, function (d) { host.activate(d._id); });
prop(app, "foregroundColor", function () { return new SolidColor(host.color(true)); }, function (c) { host.setColor(true, hexOf(c)); });
prop(app, "backgroundColor", function () { return new SolidColor(host.color(false)); }, function (c) { host.setColor(false, hexOf(c)); });
prop(app, "fonts", function () { return collection(host.fonts().map(function (f) { return { typename: "TextFont", name: f.name, postScriptName: f.name, family: f.family, style: f.style }; }), "TextFonts"); });
app.open = function (f) { return new Document(host.open(pathOf(f))); };
app.beep = function () { host.beep(); };
app.refresh = function () { host.breathe(); };
app.purge = function () {};
app.bringToFront = function () {};
app.doAction = function (action, set) { host.playAction(String(set || ""), String(action)); };
app.runMenuItem = function (id) { host.menu(typeof id === "string" ? id : idNames[id] || ""); };
app.isQuicktimeAvailable = false;
app.featureEnabled = function () { return false; };
app.openDialog = function () { var r = File.openDialog("Open", "", true); return r || []; };
app.load = function (f) { no("app.load"); };
app.system = function () { return no("Starting other programs"); };

// Action Manager: what recorded actions use. The commands our Actions panel knows work here too.
var ids = {};
function typeId(s) { s = String(s); if (!ids[s]) { ids[s] = idNames.length; idNames.push(s); } return ids[s]; }
app.charIDToTypeID = app.stringIDToTypeID = typeId;
app.typeIDToStringID = app.typeIDToCharID = function (n) { return idNames[n] || ""; };
function Descriptor() { this._v = {}; this.typename = "ActionDescriptor"; }
function put(f, conv) { Descriptor.prototype["put" + f] = function (k) { this._v[idNames[k]] = conv.apply(null, Array.prototype.slice.call(arguments, 1)); }; }
put("Double", Number); put("Integer", Number); put("LargeInteger", Number); put("String", String); put("Boolean", function (b) { return !!b; });
Descriptor.prototype.putUnitDouble = function (k, u, v) { this._v["_u" + idNames[k]] = idNames[u]; this._v[idNames[k]] = Number(v); };
put("Enumerated", function (t, v) { return idNames[v]; });
function classed(t, d) { var o = { _class: idNames[t] }; for (var k in d._v) o[k] = d._v[k]; return o; }
put("Object", classed); put("Reference", function (r) { return r._v; }); put("List", function (l) { return l._v; });
put("Path", function (f) { return pathOf(f); }); put("Class", function (c) { return idNames[c]; });
Descriptor.prototype.hasKey = function (k) { return idNames[k] in this._v; };
["getDouble", "getInteger", "getString", "getBoolean", "getUnitDoubleValue"].forEach(function (g) { Descriptor.prototype[g] = function (k) { if (!(idNames[k] in this._v)) throw new Error("The descriptor has no \"" + idNames[k] + "\"."); return this._v[idNames[k]]; }; });
prop(Descriptor.prototype, "count", function () { return Object.keys(this._v).filter(function (k) { return k.slice(0, 2) !== "_u"; }).length; });
G.ActionDescriptor = Descriptor;
G.ActionReference = function () { this._v = []; this.typename = "ActionReference"; };
G.ActionReference.prototype = {
    putEnumerated: function (c, t, v) { this._v.push({ form: "Enmr", "class": idNames[c], value: idNames[v] }); },
    putProperty: function (c, k) { this._v.push({ form: "prop", "class": idNames[c], key: idNames[k] }); },
    putClass: function (c) { this._v.push({ form: "Clss", "class": idNames[c] }); },
    putIndex: function (c, v) { this._v.push({ form: "indx", "class": idNames[c], value: v }); },
    putIdentifier: function (c, v) { this._v.push({ form: "Idnt", "class": idNames[c], value: v }); },
    putName: function (c, v) { this._v.push({ form: "name", "class": idNames[c], value: v }); },
    putOffset: function (c, v) { this._v.push({ form: "rele", "class": idNames[c], value: v }); }
};
G.ActionList = function () { this._v = []; this.typename = "ActionList"; };
["Double", "Integer", "String", "Boolean"].forEach(function (k) { G.ActionList.prototype["put" + k] = function (v) { this._v.push(v); }; });
G.ActionList.prototype.putUnitDouble = function (u, v) { this._v.push(v); };
G.ActionList.prototype.putObject = function (t, d) { this._v.push(classed(t, d)); };
G.ActionList.prototype.putReference = function (r) { this._v.push(r._v); };
G.ActionList.prototype.putEnumerated = function (t, v) { this._v.push(idNames[v]); };
app.executeAction = function (id, desc) { host.event(idNames[id] || "", desc ? desc._v : {}); return new Descriptor(); };
app.executeActionGet = function () { no("Asking for details with executeActionGet"); };
G.app = app;

// These also work without "app." in front.
["documents", "activeDocument", "foregroundColor", "backgroundColor", "preferences", "displayDialogs"].forEach(function (k) {
    Object.defineProperty(G, k, { get: function () { return app[k]; }, set: function (v) { app[k] = v; }, configurable: true });
});
["charIDToTypeID", "stringIDToTypeID", "typeIDToStringID", "typeIDToCharID", "executeAction", "executeActionGet", "doAction", "open", "beep"].forEach(function (k) { G[k] = app[k]; });
G.alert = function (m, title) { host.alert(String(m), String(title === undefined ? "" : title)); };
G.confirm = function (m, noDefault, title) { return host.confirm(String(m), !!noDefault, String(title === undefined ? "" : title)); };
G.prompt = function (m, def, title) { var r = host.prompt(String(m), def === undefined || def === null ? "" : String(def), String(title === undefined ? "" : title)); return r === undefined ? null : r; };
G.localize = function (s) { return s !== null && typeof s === "object" ? s.en || s[Object.keys(s)[0]] : String(s).replace(/^\$\$\$[^=]*=/, ""); };
G.Window = function () { no("A script window (ScriptUI)"); };
G.Window.alert = G.alert; G.Window.confirm = G.confirm; G.Window.prompt = G.prompt;
G.$ = {
    os: "Windows", version: "4.5.6", locale: "en_US", fileName: host.scriptPath(), line: 0, global: G, level: 0,
    write: function (s) { host.log(String(s), false); }, writeln: function (s) { host.log(s === undefined ? "" : String(s), true); },
    sleep: function (ms) { host.sleep(Number(ms)); }, gc: function () {}, bp: function () {},
    getenv: function () { return null; }, evalFile: function (f) { return (0, eval)(host.readScript(pathOf(f))); }
};
prop(G.$, "hiresTimer", function () { return host.timer(); });
if (!Object.prototype.reflect) Object.defineProperty(Object.prototype, "reflect", { get: function () { return { name: this.typename || typeof this }; }, set: function (v) { Object.defineProperty(this, "reflect", { value: v, writable: true, configurable: true }); }, configurable: true });
})(__host, this);
delete this.__host;
