#!/usr/bin/env node
import fs from "node:fs";
import {
  buildBitmapFont,
  loadBitmapFontSource,
} from "./bitmap-font-source.mjs";
import path from "node:path";
import process from "node:process";
import zlib from "node:zlib";
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { fileAssetBundle, fileAssetLoader } from "./gea-file-asset-bundle.mjs";

const args = process.argv.slice(2);

function readOption(name) {
  const index = args.indexOf(name);
  return index >= 0 ? args[index + 1] : undefined;
}

function hasFlag(name) {
  return args.includes(name);
}

function readAllOptions(name) {
  const values = [];
  for (let i = 0; i < args.length; i++) {
    if (args[i] === name && i + 1 < args.length) values.push(args[i + 1]);
  }
  return values;
}

function fail(message) {
  process.stderr.write(`${message}\n`);
  process.exit(1);
}

const appDir = path.resolve(
  readOption("--app-dir") ?? fail("missing --app-dir <dir>"),
);
// The app's own folder in --app-dir, when that is a staged tree which also holds
// the packages that the app imports from beside it.
const ownAppDir = path.resolve(readOption("--staged-app-dir") ?? appDir);
const cssDir = path.resolve(
  readOption("--css-dir") ?? fail("missing --css-dir <dir>"),
);
const outCpp = path.resolve(
  readOption("--out-cpp") ?? fail("missing --out-cpp <file>"),
);
const outH = path.resolve(
  readOption("--out-h") ?? fail("missing --out-h <file>"),
);
const symbolPrefix = readOption("--symbol-prefix");
const viewportWidths = parseViewportWidths(readAllOptions("--viewport-width"));
const viewportHeights = parseViewportWidths(
  readAllOptions("--viewport-height"),
);
const devicePixelRatios = parseDevicePixelRatios(
  readAllOptions("--device-pixel-ratio"),
);
const runtimeTtfFonts = hasFlag("--runtime-ttf-fonts");
// The build's module graph (gea-module-graph.json), when it has one: it names
// every stylesheet the program imports, including those of the packages it
// depends on, which no walk of the app's own directory finds.
const moduleGraphPath = readOption("--module-graph");
// "<family>=<ttf>": the family of text with no font-family, registered as
// family 0 so the engine can use it as its initial font_id
// (GEA_EMBEDDED_DEFAULT_FONT_FAMILY_ID=0). An app @font-face of the same family
// wins over the given file.
const defaultFontFace = readOption("--default-font-face");
if (defaultFontFace && !(runtimeTtfFonts && defaultFontFace.includes("=")))
  fail("--default-font-face <family>=<ttf> requires --runtime-ttf-fonts");
// Glyph rasterization supersampling. 4 (default) = antialiased coverage for
// grayscale/color panels. 1 = sample at 1:1 = NO antialiasing = crisp binary
// glyphs, which read better on 1-bit B/W e-paper than thresholded AA (every
// glyph pixel is fully on/off, so the panel's mono threshold is a no-op).
// Set per board by build-gea-vite-geatsc.mjs.
const glyphSupersample = Math.max(
  1,
  Math.round(Number(readOption("--supersample") ?? "4")) || 4,
);
// Atlas pixel depth. 8 (default) = one coverage byte per pixel. 2 = four pixels
// per byte, quantized offline to the four levels a 4-gray e-paper panel can
// actually show — the atlas costs a quarter of the flash bandwidth to read for
// no visible loss on such a panel. Set per board by build-gea-vite-geatsc.mjs.
const atlasBits = Number(readOption("--atlas-bits") ?? "8");
if (atlasBits !== 2 && atlasBits !== 8)
  fail(`unsupported --atlas-bits ${atlasBits} (expected 2 or 8)`);

const genericFamilies = new Set([
  "serif",
  "sans-serif",
  "monospace",
  "cursive",
  "fantasy",
  "system-ui",
]);

// Baseline glyph coverage for prose and UI chrome. EPUB text routinely uses
// typographic quotes, dashes and ellipses even when the language is otherwise
// plain ASCII; navigation controls also use arrows and single guillemets. If
// these codepoints are absent from the baked atlas the renderer falls back to
// `?`, despite the source TTF containing the glyph.
const embeddedFontExtraCodepoints = [
  0x00a0, // no-break space
  0x00a9, // copyright
  0x00ab, // left double guillemet
  0x00b0, // degree
  0x00b1, // plus-minus
  0x00b5, // micro sign (µs, µF)
  0x00b7, // middle dot (common UI separator; only appears in dynamic strings)
  0x00bb, // right double guillemet
  0x00d7, // multiplication sign (close buttons, 2× scale)
  0x2010, // hyphen
  0x2011, // non-breaking hyphen
  0x2013, // en dash
  0x2014, // em dash
  0x2018, // left single quotation mark
  0x2019, // right single quotation mark
  0x201c, // left double quotation mark
  0x201d, // right double quotation mark
  0x2022, // bullet
  0x2026, // ellipsis
  0x2212, // minus sign (UI −/+ controls read better than ASCII hyphen)
  0x2032, // prime
  0x2033, // double prime
  0x2039, // left single guillemet
  0x203a, // right single guillemet
  0x20ac, // euro
  0x2122, // trademark
  0x2190, // left arrow
  0x2191, // up arrow
  0x2192, // right arrow
  0x2193, // down arrow
  0x21bb, // clockwise open circle arrow
];

function baselineCodepoints() {
  const codepoints = [];
  for (let cp = 0x20; cp <= 0x7e; cp += 1) codepoints.push(cp);
  codepoints.push(...embeddedFontExtraCodepoints);
  return codepoints;
}

// Text that arrives at run time -- a song title, a contact, a phone's name -- can
// hold any letter, and nothing in the build can tell which. Its font says so with
// CSS's own descriptor, and every atlas of the family then adds those characters
// to the baseline, as far as the font has them:
//
//   @font-face { font-family: 'Inter'; src: url('inter.ttf'); unicode-range: U+00A1-017F, U+0400-045F }
function parseUnicodeRange(value) {
  const codepoints = new Set();
  for (const part of value.split(",")) {
    const range = part.trim().match(/^U\+([0-9a-f]{0,6}\?{0,6})(?:-([0-9a-f]{1,6}))?$/i);
    if (!range || range[1] === "" || (range[2] && range[1].includes("?")))
      throw new Error(`invalid unicode-range: ${part.trim()}`);
    const first = Number.parseInt(range[1].replaceAll("?", "0"), 16);
    const last = Number.parseInt(range[2] ?? range[1].replaceAll("?", "f"), 16);
    if (last < first || last > 0x10ffff) throw new Error(`invalid unicode-range: ${part.trim()}`);
    for (let codepoint = first; codepoint <= last; codepoint += 1)
      if (codepoint >= 0x20 && (codepoint < 0x7f || codepoint > 0x9f)) codepoints.add(codepoint);
  }
  return codepoints;
}

// Every atlas carries that whole baseline, at every size the app asks for. A
// glyph's area grows with the square of the size, so one display size can cost
// more than all the body sizes together -- and its text is usually a closed set:
// a tuner's note names, a clock's digits. An app narrows such an atlas by naming
// the characters it can ever render, on the rule that sets the size:
//
//   .tuner-note { font-size: 52px; --gea-font-charset: 'ABCDEFG#0123456789-' }
//
// The charset is a list of characters, so it cannot contain a `;`, and it
// replaces the baseline rather than intersecting it -- an app may name a
// codepoint the baseline omits, as long as the font has the glyph. CSS escapes
// (`\2014` for an em dash) are honoured, so a stylesheet never has to carry a
// literal non-ASCII character to name one.
function parseFontCharset(value) {
  const text = unquoteCss(value.trim());
  if (text === "") return null;
  // Space is a glyph like any other, and `?` is what the renderer substitutes
  // for one it cannot find, so neither is ever worth leaving out.
  const codepoints = new Set([0x20, 0x3f]);
  // A CSS escape is a backslash, up to six hex digits, and one optional space
  // that ends the digits rather than being a character in its own right.
  const escapeRe = /\\([0-9a-fA-F]{1,6})[ ]?|\\(.)|([\s\S])/gu;
  let escape;
  while ((escape = escapeRe.exec(text)) !== null) {
    if (escape[1] !== undefined) codepoints.add(Number.parseInt(escape[1], 16));
    else codepoints.add((escape[2] ?? escape[3]).codePointAt(0));
  }
  return codepoints;
}

// null is "unrestricted", and it wins: a size is one atlas however many rules
// ask for it, so a single rule naming that size without a charset has to take
// the atlas back to the baseline. Narrowing on the strength of the rules that
// opted in would render the other rules' text as `?`.
function mergeCharsets(a, b) {
  if (a === null || b === null) return null;
  return new Set([...a, ...b]);
}

function findCssFiles(dir, pattern = /\.css$/) {
  const files = [];
  const stack = [dir];
  while (stack.length > 0) {
    const current = stack.pop();
    if (!current || !fs.existsSync(current)) continue;
    for (const entry of fs.readdirSync(current, { withFileTypes: true })) {
      const full = path.join(current, entry.name);
      if (entry.isDirectory()) stack.push(full);
      else if (entry.isFile() && pattern.test(entry.name)) files.push(full);
    }
  }
  files.sort();
  return files;
}

function stripCssComments(css) {
  return css.replace(/\/\*[\s\S]*?\*\//g, "");
}

function unquoteCss(value) {
  const text = value.trim();
  if (
    text.length >= 2 &&
    ((text[0] === '"' && text[text.length - 1] === '"') ||
      (text[0] === "'" && text[text.length - 1] === "'"))
  ) {
    return text.slice(1, -1);
  }
  return text;
}

function firstFontFamily(value) {
  let text = value.trim();
  if (!text) return null;
  if (text[0] === '"' || text[0] === "'") {
    const quote = text[0];
    const end = text.indexOf(quote, 1);
    return end > 0 ? text.slice(1, end) : null;
  }
  const comma = text.indexOf(",");
  if (comma >= 0) text = text.slice(0, comma);
  const family = unquoteCss(text.trim());
  return family && !genericFamilies.has(family.toLowerCase()) ? family : null;
}

function parseViewportWidths(values) {
  const widths = [];
  for (const value of values) {
    for (const part of String(value).split(",")) {
      const width = Math.round(Number(part.trim()));
      if (width > 0 && !widths.includes(width)) widths.push(width);
    }
  }
  return widths;
}

function parseDevicePixelRatios(values) {
  const ratios = [];
  for (const value of values) {
    for (const part of String(value).split(",")) {
      const ratio = Number(part.trim());
      if (ratio > 0 && !ratios.includes(ratio)) ratios.push(ratio);
    }
  }
  return ratios.length > 0 ? ratios : [1];
}

function splitTopLevel(value, delimiter) {
  const out = [];
  let start = 0;
  let depth = 0;
  for (let i = 0; i < value.length; i++) {
    const char = value[i];
    if (char === "(") depth++;
    else if (char === ")" && depth > 0) depth--;
    else if (char === delimiter && depth === 0) {
      out.push(value.slice(start, i).trim());
      start = i + 1;
    }
  }
  out.push(value.slice(start).trim());
  return out.filter(Boolean);
}

function functionInner(value, name) {
  const text = value.trim();
  const prefix = `${name}(`;
  if (!text.toLowerCase().startsWith(prefix) || !text.endsWith(")"))
    return null;
  return text.slice(prefix.length, -1);
}

function uniqueSizes(sizes) {
  return sizes
    .map((size) => Math.round(size))
    .filter((size, index, list) => size > 0 && list.indexOf(size) === index);
}

function viewportCombos() {
  if (viewportWidths.length === 0 && viewportHeights.length === 0)
    return [{ width: 0, height: 0 }];
  if (viewportWidths.length === 0)
    return viewportHeights.map((height) => ({ width: 0, height }));
  if (viewportHeights.length === 0)
    return viewportWidths.map((width) => ({ width, height: 0 }));
  if (viewportWidths.length === viewportHeights.length) {
    return viewportWidths.map((width, index) => ({
      width,
      height: viewportHeights[index],
    }));
  }
  const combos = [];
  for (const width of viewportWidths) {
    for (const height of viewportHeights) combos.push({ width, height });
  }
  return combos;
}

function defaultFontSizes() {
  return uniqueSizes(devicePixelRatios.map((dpr) => 16 * dpr));
}

// Resolve a single CSS length token to ONE physical-pixel size for a specific
// (viewportWidth, viewportHeight, devicePixelRatio) combination, mirroring the
// runtime's parseLengthForNode. Returns a float (caller rounds) or null when the
// token isn't a recognized length.
//
// Crucially, clamp()/min()/max() resolve to their actual CSS *value* for the
// combination — `clamp(a, b, c)` = `max(a, min(b, c))` — NOT the union of their
// literal arguments. The old union behavior baked an atlas for every literal,
// so `clamp(46px, 17vh, 220px)` on a 200x200 board baked a 330px (220px x 1.5
// DPR) glyph atlas (~3.4 MB) that can NEVER render there (the clamp resolves to
// ~69px). Resolving correctly bakes only the size the device actually requests,
// which is also an exact atlas hit (the board's physical viewport divided by DPR
// equals its logical viewport, so vh-no-DPR here == logical-vh x DPR at runtime).
function resolveLengthForCombo(value, width, height, dpr) {
  const text = value.trim();
  const absoluteMatch = text.match(/^(\d+(?:\.\d+)?)(px)?$/);
  if (absoluteMatch) {
    const cssPx = Number(absoluteMatch[1]);
    return absoluteMatch[2] ? cssPx * dpr : cssPx;
  }
  const vwMatch = text.match(/^(\d+(?:\.\d+)?)vw$/);
  if (vwMatch) return (Number(vwMatch[1]) * width) / 100;
  const vhMatch = text.match(/^(\d+(?:\.\d+)?)vh$/);
  if (vhMatch) return (Number(vhMatch[1]) * height) / 100;
  const vminMatch = text.match(/^(\d+(?:\.\d+)?)vmin$/);
  if (vminMatch) return (Number(vminMatch[1]) * Math.min(width, height)) / 100;
  const vmaxMatch = text.match(/^(\d+(?:\.\d+)?)vmax$/);
  if (vmaxMatch) return (Number(vmaxMatch[1]) * Math.max(width, height)) / 100;
  const clampInner = functionInner(text, "clamp");
  if (clampInner !== null) {
    const parts = splitTopLevel(clampInner, ",");
    if (parts.length !== 3) return null;
    const resolved = parts.map((part) =>
      resolveLengthForCombo(part, width, height, dpr),
    );
    if (resolved.some((size) => size === null)) return null;
    const [lo, preferred, hi] = resolved;
    return Math.max(lo, Math.min(preferred, hi));
  }
  const minInner = functionInner(text, "min");
  if (minInner !== null) {
    const resolved = splitTopLevel(minInner, ",").map((part) =>
      resolveLengthForCombo(part, width, height, dpr),
    );
    if (resolved.length === 0 || resolved.some((size) => size === null))
      return null;
    return Math.min(...resolved);
  }
  const maxInner = functionInner(text, "max");
  if (maxInner !== null) {
    const resolved = splitTopLevel(maxInner, ",").map((part) =>
      resolveLengthForCombo(part, width, height, dpr),
    );
    if (resolved.length === 0 || resolved.some((size) => size === null))
      return null;
    return Math.max(...resolved);
  }
  return null;
}

function parseFontShorthandFor(value, context) {
  const match = value.match(
    /(?:^|\s)([+]?(?:\d*\.)?\d+(?:px|pt|em|rem|vw|vh|vmin|vmax|%))(?:\s*\/\s*[^\s]+)?\s+(.+)$/i,
  );
  if (!match) return null;
  return {
    family: firstFontFamily(match[2]),
    sizePxs: fontSizesFor(match[1], context),
  };
}

function fontCssSelectors(selectorText) {
  return selectorText
    .split(",")
    .map((selector) => selector.trim())
    .filter((selector) => selector.length > 0 && !selector.startsWith("@"));
}

function rememberFontTuple(tuples, fontFaces, family, sizePx, charset) {
  if (!family || !fontFaces.has(family)) return;
  const resolvedSize = sizePx ?? defaultFontSizes()[0] ?? 16;
  const key = `${family}\0${resolvedSize}`;
  const existing = tuples.get(key);
  const merged = existing
    ? mergeCharsets(existing.charset, charset ?? null)
    : (charset ?? null);
  tuples.set(key, { family, sizePx: resolvedSize, charset: merged });
}

function rememberFontTuples(tuples, fontFaces, family, sizePxs, charset) {
  if (!sizePxs || sizePxs.length === 0) {
    for (const sizePx of defaultFontSizes())
      rememberFontTuple(tuples, fontFaces, family, sizePx, null);
    return;
  }
  for (const sizePx of sizePxs)
    rememberFontTuple(tuples, fontFaces, family, sizePx, charset);
}

// The values of a rule's `src` declarations, in order. A `;` in quotes or in
// url(...) ends none, nor does a `)` in a quoted url: a data: url has them.
function srcValuesOf(block) {
  const parts = block.match(/(?:"[^"]*"|'[^']*'|\(\s*(?:"[^"]*"|'[^']*')\s*\)|\([^)]*\)|[^;"'(]|["'(])+/g) || [];
  return parts
    .map((part) => part.match(/^\s*src\s*:([\s\S]*)$/i)?.[1])
    .filter((value) => value !== undefined);
}

function isFile(file) {
  try {
    return fs.statSync(file).isFile();
  } catch {
    return false;
  }
}

// The file a url() names beside its stylesheet, or null: on the web, inline or
// missing. A url is percent-encoded, but a file name with a plain % in it that
// was written as it is still counts.
function localUrlFile(url, cssDirName) {
  if (!url || /^https?:\/\//i.test(url) || /^data:/i.test(url)) return null;
  const written = url.split(/[?#]/, 1)[0];
  const names = [written];
  try {
    names.unshift(decodeURIComponent(written));
  } catch {
    // Not percent-encoded.
  }
  for (const name of names) {
    const file = path.resolve(cssDirName, name);
    if (isFile(file)) return file;
  }
  return null;
}

// Every local file a face's src names. As in CSS the last src counts, and an
// older one is a fallback.
function fontFaceFiles(block, cssDirName) {
  return srcValuesOf(block)
    .reverse()
    .flatMap((value) => [
      ...value.matchAll(/url\(\s*(?:"([^"]*)"|'([^']*)'|([^)"']*))\s*\)/gi),
    ])
    .map((url) => localUrlFile((url[1] ?? url[2] ?? url[3]).trim(), cssDirName))
    .filter(Boolean);
}

// The one of them to bake. A .ttf or .otf comes first, wherever it is in the
// list. The runtime path takes nothing else: it embeds the file as it is, and
// stb_truetype, its default backend, does not read a .woff. (FreeType can, but
// this build is not told which backend the target has.) opentype.js, which bakes
// the atlases, also reads a .woff, whatever its name, but no .woff2 or .ttc. A
// face with nothing readable has no source.
function readableFontFile(files) {
  const sfnt = files.find((file) => /\.(ttf|otf)$/i.test(file));
  if (sfnt || runtimeTtfFonts) return sfnt ?? null;
  return files.find(hasFontSignature) ?? null;
}

// Whether a file starts as the ones that opentype.js reads.
function hasFontSignature(file) {
  const signature = fs.readFileSync(file).toString("latin1", 0, 4);
  return ["\0\x01\0\0", "true", "typ1", "OTTO", "wOFF"].includes(signature);
}

// Vite's resolver with the options it gives a stylesheet's @import, so a
// package's `style` field and `style` export condition count. Made for the
// first @import that names no file as it is: most apps have none.
let packageCssResolver = null;

function resolvePackageCss(id, cssFile) {
  packageCssResolver ??= import("vite").then(async ({ resolveConfig }) => {
    const config = await resolveConfig(
      { root: appDir, configFile: false, envFile: false, logLevel: "silent" },
      "build",
      "production",
      "production",
    );
    return config.createResolver({
      extensions: [".css"],
      mainFields: ["style"],
      conditions: ["style", "development|production"],
      tryIndex: false,
      preferRelative: true,
    });
  });
  return packageCssResolver.then((resolve) =>
    // A subpath the package does not export throws. Vite has reported it.
    resolve(id, cssFile).catch(() => undefined),
  );
}

// The local stylesheets a stylesheet's @import rules name: beside it, or in a
// package, as Vite resolves them.
async function cssImportFiles(css, cssFile) {
  const files = [];
  // A minifier leaves no space before a quote.
  const re = /@import(?:\s+|(?=["']))(?:url\(\s*)?(?:"([^"]*)"|'([^']*)'|([^"'()\s;]+))/gi;
  for (const match of css.matchAll(re)) {
    const url = (match[1] ?? match[2] ?? match[3]).trim();
    if (!url || /^(?:[a-z][a-z0-9+.-]*:|\/\/)/i.test(url)) continue;
    let file = localUrlFile(url, path.dirname(cssFile));
    // Vite adds a left out .css to a relative url too.
    if (!file && /^(?:\.\.?\/|[^./])/.test(url))
      file = await resolvePackageCss(url.split(/[?#]/, 1)[0], cssFile);
    if (file?.endsWith(".css")) files.push(path.normalize(file));
  }
  return files;
}

// A mistake in one of the app's own rules stops the build. One in a package's,
// which the app cannot mend and may not even use, costs that descriptor alone.
function parseFontFaces(css, cssFile, own) {
  const faces = [];
  const cssDirName = path.dirname(cssFile);
  const re = /@font-face\s*\{([^}]+)\}/gi;
  let match;
  while ((match = re.exec(css)) !== null) {
    const block = match[1];
    const familyMatch = block.match(
      /font-family\s*:\s*(?:"([^"]+)"|'([^']+)'|([^;]+))/i,
    );
    const family = familyMatch
      ? unquoteCss((familyMatch[1] ?? familyMatch[2] ?? familyMatch[3]).trim())
      : null;
    const files = fontFaceFiles(block, cssDirName);
    if (family && files.length > 0) {
      const embeddedMatch = block.match(
        /--gea-font-source\s*:\s*url\(\s*(?:"([^"]+)"|'([^']+)'|([^)"']+))\s*\)/i,
      );
      const problems = [];
      const problem = (message) => (own ? fail(message) : problems.push(message));
      let embedded = embeddedMatch
        ? path.resolve(
            cssDirName,
            (embeddedMatch[1] ?? embeddedMatch[2] ?? embeddedMatch[3]).trim(),
          )
        : null;
      if (embedded && !fs.existsSync(embedded)) {
        problem(`missing bitmap font source: ${embedded}`);
        embedded = null;
      }
      const unicodeRange = block.match(/unicode-range\s*:\s*([^;]+)/i);
      let codepoints = null;
      try {
        if (unicodeRange) codepoints = parseUnicodeRange(unicodeRange[1]);
      } catch (error) {
        problem(error.message);
      }
      // A bitmap font source is baked in place of the src, whatever that is. The
      // runtime path does not use one.
      const src =
        readableFontFile(files) ??
        (embedded && !runtimeTtfFonts ? files[0] : null);
      faces.push({
        family,
        own,
        src,
        embedded,
        files,
        codepoints,
        distance: distanceFromRegular(block),
        problems,
      });
    }
  }
  return faces;
}

// The stylesheets the module graph names: a module's own file, or one that a
// module imports. They keep their real paths, so a relative url() in a
// package's @font-face still resolves beside that package's stylesheet.
function moduleGraphCssFiles() {
  if (!moduleGraphPath || !fs.existsSync(moduleGraphPath)) return [];
  let modules;
  try {
    modules = JSON.parse(fs.readFileSync(moduleGraphPath, "utf8")).modules || [];
  } catch (error) {
    fail(`unreadable module graph ${moduleGraphPath}: ${error.message}`);
  }
  const files = new Set();
  for (const module of Array.isArray(modules) ? modules : Object.values(modules)) {
    const named = [module.file, module.id];
    for (const imported of module.imports || []) named.push(imported?.resolvedId);
    for (const name of named) {
      if (typeof name !== "string") continue;
      const file = name.split(/[?#]/, 1)[0];
      if (file.endsWith(".css") && path.isAbsolute(file) && fs.existsSync(file))
        files.add(file);
    }
  }
  return [...files].sort();
}

// How far a face is from regular text, 0 being it: a family has one font here,
// whatever weight and style the text asks for. Among weights it is CSS's order
// for a wanted 400: up to 500, then the lighter ones, then the bolder.
function distanceFromRegular(block) {
  const value = (name) =>
    block.match(new RegExp(`(?:^|[;\\s])${name}\\s*:\\s*([^;]+)`, "i"))?.[1].trim().toLowerCase() ?? "normal";
  const weights = value("font-weight")
    .split(/\s+/)
    .map((weight) => ({ normal: 400, bold: 700 })[weight] ?? Number(weight))
    .filter(Number.isFinite);
  const low = weights.length > 0 ? Math.min(...weights) : 400;
  const high = weights.length > 0 ? Math.max(...weights) : 400;
  let distance = 0;
  if (low > 500) distance = low;
  else if (low > 400) distance = low - 400;
  else if (high < 400) distance = 500 - high;
  return distance + (value("font-style") === "normal" ? 0 : 10000);
}

// The face of a family to bake, from the rules of one place: the most regular
// one with a file this build reads, the first of equals. A family can be split
// into files by unicode-range, with Latin seldom the first: then only a file
// with Latin will do, whatever its weight, since the others would leave most
// text blank. A range that states Latin tells such a family: where none does, a
// range adds characters to the baseline (see parseUnicodeRange), and only makes
// its file the second of equals.
function chooseFontFace(faces, canBake) {
  const hasLatin = (face) => !face.codepoints || face.codepoints.has(0x41);
  const isSplit = faces.some((face) => face.codepoints?.has(0x41));
  return (isSplit ? faces.filter(hasLatin) : faces)
    .filter((face) => face.src)
    .sort((a, b) => a.distance - b.distance || hasLatin(b) - hasLatin(a))
    .find(canBake) ?? null;
}

async function collectSourceFontFaces() {
  // Where a family's rules can be, the app's own first, so that they override a
  // package's: the app, whatever the project shares between its apps (the
  // project is the directory this ran in), the stylesheets the program imports
  // from elsewhere, a package's for one, and the ones all of these @import.
  // Last, the packages installed in the app's folder, imported or not.
  const isInstalled = (dir) => (file) =>
    path.relative(dir, file).split(path.sep).includes("node_modules");
  const cssFilesOf = (dir) => {
    const files = findCssFiles(dir);
    return {
      files: files.filter((file) => !isInstalled(dir)(file)),
      installed: files.filter(isInstalled(dir)),
    };
  };
  const own = [ownAppDir, path.join(process.cwd(), "components")].map(cssFilesOf);
  const imported = [];
  const seen = new Set(own.flatMap(({ files }) => files));
  const add = (file) => {
    if (seen.has(file)) return;
    seen.add(file);
    imported.push(file);
  };
  moduleGraphCssFiles().forEach(add);
  // What the staged build copied beside the app counts as imported.
  const staged = cssFilesOf(appDir);
  staged.files.forEach(add);
  // The first two are the app's own.
  const places = [
    ...own.map(({ files }) => files),
    imported,
    [...new Set([...own, staged].flatMap(({ installed }) => installed))],
  ];
  const families = new Map();
  for (const [place, files] of places.entries()) {
    // `imported` grows while it is read, by what each stylesheet imports.
    for (const file of files) {
      if (place === 3 && seen.has(file)) continue;
      const css = stripCssComments(fs.readFileSync(file, "utf8"));
      if (place < 3) (await cssImportFiles(css, file)).forEach(add);
      for (const face of parseFontFaces(css, file, place < 2)) {
        if (!families.has(face.family)) families.set(face.family, places.map(() => []));
        families.get(face.family)[place].push(face);
      }
    }
  }
  const fontFaces = new Map();
  fontFaces.embeddedSources = new Map();
  fontFaces.codepoints = new Map();
  const warnings = new Map();
  // A font of the app's own that cannot be parsed stops the build when it is
  // baked. A package's is passed over instead. Only the families that the app
  // uses are worth the parsing.
  let usedFamilies = null;
  const canBake = (face) => {
    if (runtimeTtfFonts || face.own || face.embedded) return true;
    usedFamilies ??= new Set(familiesNamedByBuild(families));
    if (!usedFamilies.has(face.family)) return true;
    try {
      parseFontFile(loadOpentype(), face.src);
      return true;
    } catch (error) {
      face.parseError = error.message;
      return false;
    }
  };
  for (const [family, facesByPlace] of families) {
    let face = null;
    // Only the app's own rule comes before the file of --default-font-face.
    const usable = family === defaultFamilyName() ? facesByPlace.slice(0, 2) : facesByPlace;
    for (const faces of usable) face ??= chooseFontFace(faces, canBake);
    if (!face) {
      const [{ files }] = facesByPlace.flat();
      const unparsed = facesByPlace.flat().find(({ parseError }) => parseError);
      // --default-font-face brings that family's file itself.
      if (family !== defaultFamilyName())
        warnings.set(family, `"${family}" is not baked: ` + (unparsed
          ? `${unparsed.src} cannot be parsed (${unparsed.parseError}).`
          : `${files[0]} is in a format this build cannot read. Add a .ttf or .otf to its @font-face src.`));
      continue;
    }
    fontFaces.set(family, face.src);
    if (face.embedded) fontFaces.embeddedSources.set(family, face.embedded);
    if (face.codepoints) fontFaces.codepoints.set(family, face.codepoints);
    if (face.problems.length > 0)
      warnings.set(family, `"${family}" is baked without part of its @font-face: ${face.problems.join(", ")}`);
  }
  if (warnings.size > 0) {
    for (const family of familiesNamedByBuild(warnings))
      process.stderr.write(`generate-gea-embedded-fonts: ${warnings.get(family)}\n`);
  }
  return fontFaces;
}

// Every (viewport, DPR) the board renders at. Font sizes and media queries are
// resolved once per context, so a rule that cannot apply on this board bakes
// nothing.
function fontContexts() {
  const contexts = [];
  for (const dpr of devicePixelRatios) {
    for (const { width, height } of viewportCombos())
      contexts.push({ width, height, dpr });
  }
  return contexts;
}

function fontSizesFor(value, context) {
  const size = resolveLengthForCombo(
    value,
    context.width,
    context.height,
    context.dpr,
  );
  return size === null ? [] : uniqueSizes([size]);
}

// One media feature against a context: true, false, or null when the generator
// cannot know (colour depth, monochrome, hover, ...). Widths are compared in CSS
// px, the physical viewport divided by the DPR, as the runtime compares them.
function evaluateMediaFeature(feature, context) {
  const match = feature
    .trim()
    .toLowerCase()
    .match(/^(min-|max-)?(width|height)\s*:\s*(\d+(?:\.\d+)?)(px|em|rem)?$/);
  if (!match) return null;
  const physical = match[2] === "width" ? context.width : context.height;
  if (!physical || !context.dpr) return null;
  const css = physical / context.dpr;
  const limit = Number(match[3]) * (match[4] === "em" || match[4] === "rem" ? 16 : 1);
  if (match[1] === "min-") return css >= limit;
  if (match[1] === "max-") return css <= limit;
  return css === limit;
}

function evaluateMediaQuery(query, context) {
  let text = query.trim().toLowerCase();
  if (text.startsWith("only ")) text = text.slice(5).trim();
  if (text.startsWith("not ")) return null;
  let result = true;
  for (const part of text.split(/\s+and\s+/)) {
    const term = part.trim();
    let value;
    if (term === "" || term === "all" || term === "screen") value = true;
    else if (term === "print") value = false;
    else if (term.startsWith("(") && term.endsWith(")"))
      value = evaluateMediaFeature(term.slice(1, -1), context);
    else value = null;
    if (value === false) return false;
    if (value === null) result = null;
  }
  return result;
}

// An at-rule prelude as a condition: `@media` lists are ORed; every other
// block at-rule (`@supports`, `@layer`, `@keyframes`, ...) may apply.
function evaluateAtRule(prelude, context) {
  const match = prelude.match(/^@media\b(.*)$/is);
  if (!match) return null;
  let result = false;
  for (const query of splitTopLevel(match[1], ",")) {
    const value = evaluateMediaQuery(query, context);
    if (value === true) return true;
    if (value === null) result = null;
  }
  return result;
}

// Style rules in source order, each with the at-rule preludes around it.
function cssStyleRules(css) {
  const rules = [];
  const stack = [];
  let boundary = 0;
  for (let i = 0; i < css.length; i++) {
    const ch = css[i];
    if (ch === ";") boundary = i + 1;
    else if (ch === "}") {
      stack.pop();
      boundary = i + 1;
    } else if (ch === "{") {
      const prelude = css.slice(boundary, i).trim();
      if (prelude.startsWith("@")) {
        stack.push(prelude);
        boundary = i + 1;
        continue;
      }
      const close = css.indexOf("}", i + 1);
      if (close < 0) break;
      rules.push({
        selector: prelude,
        body: css.slice(i + 1, close),
        atRules: [...stack],
      });
      i = close;
      boundary = close + 1;
    }
  }
  return rules;
}

function ruleApplies(rule, context) {
  let result = true;
  for (const prelude of rule.atRules) {
    const value = evaluateAtRule(prelude, context);
    if (value === false) return false;
    if (value === null) result = null;
  }
  return result;
}

function parseFontDeclarations(body) {
  const declarations = [];
  for (const declaration of body.split(";")) {
    const colon = declaration.indexOf(":");
    if (colon <= 0) continue;
    let value = declaration.slice(colon + 1).trim();
    const important = /!\s*important\s*$/i.test(value);
    if (important) value = value.replace(/!\s*important\s*$/i, "").trim();
    declarations.push({
      name: declaration.slice(0, colon).trim().toLowerCase(),
      value,
      important,
    });
  }
  return declarations;
}

// The families and atlas sizes the app's CSS can ask for on this board.
//
// Rules are walked per (viewport, DPR) context in source order. A rule whose
// media query cannot match the board is skipped. A rule that certainly applies
// REPLACES the sizes earlier rules gave the same selector, because the same
// selector later in the same file wins the cascade; a normal size after an
// `!important` one loses outright. A rule whose condition the generator cannot evaluate
// (`@media (monochrome)`, `@supports`) may or may not apply, so its sizes are
// added to the earlier ones instead. A desktop size that a board's own
// `@media (max-width: ...)` branch overrides therefore bakes no atlas there.
// The app's element tree from the build IR (`gea-ir.json` beside the CSS):
// every component template's elements with their static classes, the literal
// classes a dynamic `class` slot can add, and literal inline font sizes and
// families. List rows and conditional branches hang under their slot's
// element; a component's root hangs under every element that mounts it. A root
// nothing mounts sits under the document. Returns null without an IR.
function fontElementGraph() {
  const irPath = path.join(cssDir, "gea-ir.json");
  if (!fs.existsSync(irPath)) return null;
  let ir;
  try {
    ir = JSON.parse(fs.readFileSync(irPath, "utf8"));
  } catch {
    return null;
  }
  if (!Array.isArray(ir?.components)) return null;
  const elements = [];
  const componentRoots = new Map();
  const mountParents = new Map();
  const literal = (expr) => {
    const text = String(expr ?? "").trim();
    if (/^[+]?(?:\d*\.)?\d+$/.test(text)) return `${text}px`;
    const quoted = text.match(/^(['"`])([^'"`$]*)\1$/);
    return quoted ? quoted[2].trim() : null;
  };
  const isTemplate = (value) => value && typeof value === "object" && typeof value.html === "string" && Array.isArray(value.slots);
  const nestedTemplates = (value, found = []) => {
    if (isTemplate(value)) found.push(value);
    else if (Array.isArray(value)) for (const item of value) nestedTemplates(item, found);
    else if (value && typeof value === "object") for (const item of Object.values(value)) nestedTemplates(item, found);
    return found;
  };
  const build = (template, parents) => {
    const roots = parseTemplateElements(template.html);
    for (const root of roots) root.parents = parents;
    const register = (element) => {
      elements.push(element);
      element.children.forEach(register);
    };
    roots.forEach(register);
    const at = (walkKinds) => {
      let element = roots[0] ?? null;
      for (const step of walkKinds ?? []) {
        if (!element || !("elem" in step)) break;
        element = element.children[step.elem] ?? null;
      }
      return element;
    };
    for (const slot of template.slots) {
      const element = at(slot.walkKinds);
      if (!element) continue;
      if (slot.kind === "style" && Array.isArray(slot.exprObjectFields)) {
        for (const field of slot.exprObjectFields) {
          if (field?.name === "fontSize") element.inlineSize = literal(field.expr);
          else if (field?.name === "fontFamily") {
            const value = literal(field.expr);
            element.inlineFamily = value ? firstFontFamily(value) : null;
          }
        }
      } else if (slot.kind === "class") {
        const expr = String(slot.expr ?? "");
        const strings = [...expr.matchAll(/(['"])((?:(?!\1).)*)\1/g)].map((match) => match[2]);
        if (strings.length === 0 || expr.includes("${") || /\+/.test(expr)) element.open = true;
        for (const value of strings) for (const name of value.split(/\s+/)) if (name) element.classes.add(name);
      } else if (slot.kind === "mount" && slot.payload?.tag) {
        if (!mountParents.has(slot.payload.tag)) mountParents.set(slot.payload.tag, []);
        mountParents.get(slot.payload.tag).push(element);
      }
      for (const nested of nestedTemplates(slot.payload)) build(nested, [element]);
    }
    return roots;
  };
  for (const component of ir.components) {
    if (!isTemplate(component.template)) continue;
    componentRoots.set(component.exportName, build(component.template, null));
  }
  for (const [name, roots] of componentRoots) {
    const parents = mountParents.get(name);
    if (parents) for (const root of roots) root.parents = parents;
  }
  return { elements };
}

// Elements of a minified template: tags, `class` attributes, nesting.
function parseTemplateElements(html) {
  const voidTags = new Set(["area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "source", "track", "wbr"]);
  const roots = [];
  const stack = [];
  const tagPattern = /<!--[\s\S]*?-->|<\/([a-zA-Z][\w-]*)\s*>|<([a-zA-Z][\w-]*)((?:\s+[^\s=>\/]+(?:=(?:"[^"]*"|'[^']*'|[^\s>]+))?)*)\s*(\/?)>/g;
  for (const match of html.matchAll(tagPattern)) {
    if (match[0].startsWith("<!--")) continue;
    if (match[1]) {
      const name = match[1].toLowerCase();
      while (stack.length) if (stack.pop().tag === name) break;
      continue;
    }
    const tag = match[2].toLowerCase();
    const classAttr = (match[3] ?? "").match(/\sclass=(?:"([^"]*)"|'([^']*)'|([^\s>]+))/);
    const element = {
      tag,
      classes: new Set((classAttr ? classAttr[1] ?? classAttr[2] ?? classAttr[3] : "").split(/\s+/).filter(Boolean)),
      children: [],
      parents: null,
      parent: stack[stack.length - 1] ?? null,
    };
    if (element.parent) {
      element.parent.children.push(element);
      element.parents = [element.parent];
    } else roots.push(element);
    if (!match[4] && !voidTags.has(tag)) stack.push(element);
  }
  return roots;
}

// Which elements a selector can style, judged on its last compound selector
// (tag and classes; pseudo-classes ignored). That over-matches descendant and
// state selectors, which only ever bakes a size for one family too many. An id
// or attribute selector, or an element whose classes are computed, matches.
function selectorMatcher(selector) {
  const compound = selector.trim().split(/\s*[\s>+~]\s*/).pop() ?? "";
  const bare = compound.replace(/::?[\w-]+(\([^)]*\))?/g, "");
  if (/[#\[]/.test(bare)) return () => true;
  const tag = bare.match(/^([a-zA-Z][\w-]*|\*)/)?.[1]?.toLowerCase() ?? null;
  const classes = [...bare.matchAll(/\.([\w-]+)/g)].map((match) => match[1]);
  const document = tag === "html" || tag === "body" || /:root\b/.test(compound);
  return (element) => {
    if (element === "document") return document;
    if (document) return false;
    if (element.open) return true;
    if (tag && tag !== "*" && tag !== element.tag) return false;
    return classes.every((name) => element.classes.has(name));
  };
}

// The families an element's text can be drawn in: its own family rules and
// inline family, else its parents'. At the document it is whatever html/body/
// :root name, else the default face. null = unknowable (bake for all).
function familyResolver(graph, familySelectors, defaultFamily) {
  const matchers = [...familySelectors].map(([selector, families]) => ({ matches: selectorMatcher(selector), families }));
  const documentFamilies = new Set();
  for (const { matches, families } of matchers)
    if (matches("document")) for (const family of families) documentFamilies.add(family);
  if (documentFamilies.size === 0 && defaultFamily) documentFamilies.add(defaultFamily);
  const memo = new Map();
  const resolve = (element) => {
    if (memo.has(element)) return memo.get(element);
    memo.set(element, new Set());  // a mount cycle contributes nothing
    let result;
    const own = new Set();
    if (element.inlineFamily) own.add(element.inlineFamily);
    for (const { matches, families } of matchers)
      if (matches(element)) for (const family of families) own.add(family);
    if (element.open && matchers.length > 0) result = null;
    else if (own.size > 0) result = own;
    else if (!element.parents) result = documentFamilies;
    else {
      result = new Set();
      for (const parent of element.parents) {
        const families = resolve(parent);
        if (families === null) {
          result = null;
          break;
        }
        for (const family of families) result.add(family);
      }
    }
    memo.set(element, result);
    return result;
  };
  return resolve;
}

function defaultFamilyName() {
  if (!defaultFontFace || !defaultFontFace.includes("=")) return null;
  return defaultFontFace.slice(0, defaultFontFace.indexOf("="));
}

function collectUsedFontTuples(fontFaces) {
  const tuples = new Map();
  const usedFamilies = new Set();
  const inheritedSizes = new Map();
  // selector -> families it names; selector -> sizes it sets with no family.
  const familySelectors = new Map();
  const inheritedBySelector = new Map();
  const rememberInherited = (sizePx, charset) => {
    inheritedSizes.set(
      sizePx,
      inheritedSizes.has(sizePx)
        ? mergeCharsets(inheritedSizes.get(sizePx), charset)
        : charset,
    );
  };
  const contexts = fontContexts();
  for (const file of findCssFiles(cssDir)) {
    const rules = cssStyleRules(stripCssComments(fs.readFileSync(file, "utf8")))
      .map((rule) => ({
        ...rule,
        selectors: fontCssSelectors(rule.selector),
        declarations: parseFontDeclarations(rule.body),
      }))
      .filter((rule) => rule.selectors.length > 0);
    for (const context of contexts) {
      const selectorStates = new Map();
      for (const rule of rules) {
        const applies = ruleApplies(rule, context);
        if (applies === false) continue;
        let family = null;
        let sizePxs = null;
        let important = false;
        let charset = null;
        for (const { name, value, important: flag } of rule.declarations) {
          if (name === "font-family") family = firstFontFamily(value);
          else if (name === "font-size") {
            sizePxs = fontSizesFor(value, context);
            important = flag;
          } else if (name === "font") {
            const shorthand = parseFontShorthandFor(value, context);
            if (shorthand) {
              family = shorthand.family;
              sizePxs = shorthand.sizePxs;
              important = flag;
            }
          } else if (name === "--gea-font-charset")
            charset = parseFontCharset(value);
        }
        for (const selector of rule.selectors) {
          const state = selectorStates.get(selector) ?? {
            families: new Set(),
            sizes: new Map(),
            important: false,
          };
          if (family) state.families.add(family);
          // Only a rule that names a size has an opinion about that size's
          // atlas. A rule on the same selector that just sets a colour must not
          // widen or replace it.
          // A normal declaration never beats an earlier `!important` one.
          if (sizePxs && !(state.important && !important)) {
            if (applies === true) {
              state.sizes = new Map();
              state.important = important;
            }
            for (const sizePx of sizePxs) {
              state.sizes.set(
                sizePx,
                state.sizes.has(sizePx)
                  ? mergeCharsets(state.sizes.get(sizePx), charset)
                  : charset,
              );
            }
          }
          selectorStates.set(selector, state);
        }
      }
      for (const [selector, state] of selectorStates) {
        for (const family of state.families) {
          if (fontFaces.has(family)) usedFamilies.add(family);
          if (state.sizes.size === 0)
            rememberFontTuples(tuples, fontFaces, family, [], null);
          for (const [sizePx, charset] of state.sizes)
            rememberFontTuples(tuples, fontFaces, family, [sizePx], charset);
          if (!familySelectors.has(selector)) familySelectors.set(selector, new Set());
          familySelectors.get(selector).add(family);
        }
        if (state.families.size === 0 && state.sizes.size > 0) {
          const sizes = inheritedBySelector.get(selector) ?? new Map();
          for (const [sizePx, charset] of state.sizes)
            sizes.set(sizePx, sizes.has(sizePx) ? mergeCharsets(sizes.get(sizePx), charset) : charset);
          inheritedBySelector.set(selector, sizes);
        }
      }
    }
  }
  // A family-less size (a CSS rule, or an inline JSX `style={{ fontSize }}`)
  // takes its family from the element it lands on: that element's own family
  // rules, else its parent's, up to the document. The build IR has every
  // component's element tree, so pair each such size with the families of the
  // elements it actually reaches. Whatever the tree cannot answer (a computed
  // class name, a selector no static element matches, no IR at all) falls back
  // to every family the app uses, so nothing that is drawn goes unbaked.
  const graph = fontElementGraph();
  const resolveFamilies = graph
    ? familyResolver(graph, familySelectors, defaultFamilyName())
    : null;
  const bakeFor = (families, sizes) => {
    if (families === null) {
      for (const [sizePx, charset] of sizes) rememberInherited(sizePx, charset);
      return;
    }
    for (const family of families)
      for (const [sizePx, charset] of sizes)
        rememberFontTuples(tuples, fontFaces, family, [sizePx], charset);
  };
  for (const [selector, sizes] of inheritedBySelector) {
    const matcher = selectorMatcher(selector);
    const elements = graph ? graph.elements.filter((element) => matcher(element)) : [];
    if (!resolveFamilies || elements.length === 0) {
      bakeFor(null, sizes);
      continue;
    }
    for (const element of elements) bakeFor(resolveFamilies(element), sizes);
  }
  for (const element of graph?.elements ?? []) {
    if (!element.inlineSize) continue;
    const sizes = new Map();
    for (const context of contexts)
      for (const sizePx of fontSizesFor(element.inlineSize, context)) sizes.set(sizePx, null);
    if (sizes.size === 0) continue;
    if (element.inlineFamily && fontFaces.has(element.inlineFamily)) usedFamilies.add(element.inlineFamily);
    bakeFor(resolveFamilies(element), sizes);
  }
  // A font-size on a selector that never declares font-family applies to text
  // whose family is inherited from an ancestor element. Which ancestor is
  // unknowable from CSS alone, so bake that size for every family the app
  // uses — otherwise the runtime's nearest-size fallback silently renders
  // such text from whatever atlas exists (e.g. the family's default 16px).
  // Sizes declared alongside a family stay exact pairs: spreading them across
  // families would bake atlases no element resolves to (a display family's
  // huge numeral size costs hundreds of KB at the body family).
  if (inheritedSizes.size > 0) {
    for (const family of usedFamilies) {
      for (const [sizePx, charset] of inheritedSizes) {
        rememberFontTuples(tuples, fontFaces, family, [sizePx], charset);
      }
    }
  }
  return [...tuples.values()].sort(
    (a, b) => a.family.localeCompare(b.family) || a.sizePx - b.sizePx,
  );
}

function loadOpentype() {
  const packageJsons = [
    path.join(
      path.dirname(fileURLToPath(import.meta.url)),
      "..",
      "package.json",
    ),
    path.join(appDir, "package.json"),
    path.join(process.cwd(), "package.json"),
  ];
  for (const packageJson of packageJsons) {
    if (!fs.existsSync(packageJson)) continue;
    try {
      return createRequire(packageJson)("opentype.js");
    } catch {
      // Try the next package root.
    }
  }
  fail("missing opentype.js from the @geastack/core installation");
}

function parseFontFile(opentype, fontPath) {
  const fontBuffer = fs.readFileSync(fontPath);
  return opentype.parse(
    fontBuffer.buffer.slice(
      fontBuffer.byteOffset,
      fontBuffer.byteOffset + fontBuffer.byteLength,
    ),
  );
}

function rasterizeFont(
  opentype,
  fontPath,
  family,
  familyId,
  sizePx,
  fontId,
  charset,
  declared,
) {
  const font = parseFontFile(opentype, fontPath);

  const scale = sizePx / font.unitsPerEm;
  const ascender = Math.ceil(font.ascender * scale);
  const descender = Math.ceil(Math.abs(font.descender * scale));
  const lineHeight = ascender + descender;
  const glyphs = [];
  const glyphBitmaps = [];

  const codepoints = charset
    ? [...charset].sort((a, b) => a - b)
    : baselineCodepoints();
  if (!charset && declared) {
    const baseline = new Set(codepoints);
    for (const cp of [...declared].sort((a, b) => a - b))
      if (!baseline.has(cp) && font.charToGlyphIndex(String.fromCodePoint(cp)) !== 0)
        codepoints.push(cp);
  }

  const sourceGlyphs = [];
  for (const cp of codepoints) {
    const glyph = font.charToGlyph(String.fromCodePoint(cp));
    sourceGlyphs.push(glyph);
    const advance = Math.round((glyph.advanceWidth ?? 0) * scale);
    const bounds = glyph.getBoundingBox();
    const x0 = Math.floor(bounds.x1 * scale);
    const y0 = Math.floor(-bounds.y2 * scale);
    const x1 = Math.ceil(bounds.x2 * scale);
    const y1 = Math.ceil(-bounds.y1 * scale);
    const gw = Math.max(x1 - x0, 0);
    const gh = Math.max(y1 - y0, 0);
    const bitmap = new Uint8Array(gw * gh);

    if (gw > 0 && gh > 0) {
      rasterizeGlyph(
        glyph.getPath(0, 0, sizePx).commands,
        bitmap,
        gw,
        gh,
        x0,
        y0,
      );
    }

    glyphs.push({
      codepoint: cp,
      sourceX: 0,
      sourceY: 0,
      width: gw,
      height: gh,
      advance,
      bearingX: x0,
      bearingY: -y0,
    });
    glyphBitmaps.push({ data: bitmap, width: gw, height: gh });
  }

  const kerning = kerningPairsFor(font, codepoints, sourceGlyphs, scale);
  // The runtime applies a pair only on top of a 1/16 px advance, so a kerned
  // font carries both; an unkerned one (every monospace face) stays as it was.
  if (kerning.length > 0) {
    for (let i = 0; i < glyphs.length; i += 1)
      glyphs[i].advance16 = advance16For(sourceGlyphs[i].advanceWidth, scale);
  }

  if (atlasBits === 8) {
    const packed = packedFont(glyphs, glyphBitmaps, sourceGlyphs, kerning, scale);
    if (packed)
      return {
        id: fontId,
        family,
        familyId,
        sizePx,
        lineHeight,
        ascender,
        descender,
        ...packed,
      };
  }

  const { atlasWidth, atlasHeight } = packGlyphAtlas(glyphs);
  if (atlasWidth === 0 || atlasHeight === 0) {
    return {
      id: fontId,
      family,
      familyId,
      sizePx,
      lineHeight,
      ascender,
      descender,
      glyphs,
      atlasWidth: 1,
      atlasHeight: 1,
      atlasBits,
      atlasData: new Uint8Array(1),
      kerning,
    };
  }

  const atlasData = new Uint8Array(atlasWidth * atlasHeight);
  for (let i = 0; i < glyphs.length; i += 1) {
    const glyph = glyphs[i];
    const bitmap = glyphBitmaps[i];
    // Quantize per glyph, not across the packed atlas: the neighbourhood rules
    // below must not see a neighbouring glyph's ink through the 1px padding.
    const source =
      atlasBits === 2
        ? quantizeCoverageToLevels(bitmap.data, bitmap.width, bitmap.height)
        : bitmap.data;
    for (let row = 0; row < bitmap.height; row += 1) {
      for (let col = 0; col < bitmap.width; col += 1) {
        atlasData[(glyph.sourceY + row) * atlasWidth + glyph.sourceX + col] =
          source[row * bitmap.width + col];
      }
    }
  }

  return {
    id: fontId,
    family,
    familyId,
    sizePx,
    lineHeight,
    ascender,
    descender,
    glyphs,
    atlasWidth,
    atlasHeight,
    atlasBits,
    atlasData:
      atlasBits === 2
        ? packLevelsTo2Bit(atlasData, atlasWidth, atlasHeight)
        : atlasData,
    kerning,
  };
}

// A 1/16 px advance whose runtime rounding, (advance16 + 8) >> 4, lands on the
// same whole pixel as the font's own rounded advance. Rounding twice can push
// a fraction just under one half up a pixel; one sixteenth off keeps the
// layout every board had before advances carried sixteenths.
function advance16For(advanceWidth, scale) {
  const exact = (advanceWidth ?? 0) * scale;
  let advance16 = Math.round(exact * 16);
  if ((advance16 + 8) >> 4 > Math.round(exact)) advance16 -= 1;
  return advance16;
}

// The packed form (PackedGlyph in graphics/font.h): each glyph's own tight box
// at 4 bits per pixel in one flat byte stream, an 8-byte record per glyph,
// codepoints as ranges, kerning as class tables. Returns null when any value
// does not fit the packed fields (a huge display size): that font keeps the
// wide form, so every font still bakes.
function packedFont(glyphs, glyphBitmaps, sourceGlyphs, kerning, scale) {
  const order = glyphs
    .map((glyph, index) => index)
    .sort((a, b) => glyphs[a].codepoint - glyphs[b].codepoint);
  const bytes = [];
  const records = [];
  for (const index of order) {
    const glyph = glyphs[index];
    const bitmap = glyphBitmaps[index];
    const advance16 = advance16For(sourceGlyphs[index].advanceWidth, scale);
    const offset = bytes.length;
    if (
      offset >= 1 << 20 ||
      advance16 < 0 || advance16 > 4095 ||
      glyph.width > 255 || glyph.height > 255 ||
      glyph.bearingX < -128 || glyph.bearingX > 127 ||
      glyph.bearingY < -128 || glyph.bearingY > 127
    )
      return null;
    const stride = (glyph.width + 1) >> 1;
    for (let row = 0; row < glyph.height; row += 1) {
      for (let byte = 0; byte < stride; byte += 1) {
        const col = byte * 2;
        const hi = Math.round(bitmap.data[row * glyph.width + col] / 17);
        const lo = col + 1 < glyph.width
          ? Math.round(bitmap.data[row * glyph.width + col + 1] / 17)
          : 0;
        bytes.push((hi << 4) | lo);
      }
    }
    records.push({
      codepoint: glyph.codepoint,
      offset,
      advance16,
      width: glyph.width,
      height: glyph.height,
      bearingX: glyph.bearingX,
      bearingY: glyph.bearingY,
    });
  }
  if (bytes.length >= 1 << 20) return null;
  const ranges = [];
  records.forEach((record, index) => {
    const last = ranges[ranges.length - 1];
    if (last && last.first + last.count === record.codepoint && last.count < 65535) last.count += 1;
    else ranges.push({ first: record.codepoint, count: 1, index });
  });
  if (records.length > 65535) return null;
  return {
    packed: true,
    glyphs: records,
    ranges,
    atlasWidth: Math.max(bytes.length, 1),
    atlasHeight: 1,
    atlasBits: 4,
    atlasData: Uint8Array.from(bytes.length ? bytes : [0]),
    ...packedKerning(records, kerning),
  };
}

// Class-based kerning (the layout LVGL uses): glyphs whose kerning row is
// identical share a left class, identical columns share a right class, and one
// byte per (left class, right class) holds the adjustment in 1/16 px >> shift.
// The shift is the smallest that fits every value in a signed byte. When the
// class tables would not be smaller than the pair list, or a side needs more
// than 255 classes, the font keeps the pair list.
function packedKerning(records, kerning) {
  if (kerning.length === 0) return { kerning: [] };
  const indexOf = new Map(records.map((record, index) => [record.codepoint, index]));
  let maxAbs = 0;
  for (const pair of kerning) maxAbs = Math.max(maxAbs, Math.abs(pair.adjustment16));
  let shift = 0;
  while (Math.round(maxAbs / (1 << shift)) > 127) shift += 1;
  const count = records.length;
  const rows = Array.from({ length: count }, () => new Map());
  for (const pair of kerning) {
    const value = Math.round(pair.adjustment16 / (1 << shift));
    if (value !== 0) rows[indexOf.get(pair.left)].set(indexOf.get(pair.right), value);
  }
  const rowKey = (row) => [...row].sort((a, b) => a[0] - b[0]).join(";");
  const leftClassOf = new Map();
  const leftClass = rows.map((row) => {
    const key = rowKey(row);
    if (!leftClassOf.has(key)) leftClassOf.set(key, leftClassOf.size);
    return leftClassOf.get(key);
  });
  const leftRows = [];
  rows.forEach((row, index) => { leftRows[leftClass[index]] ??= row; });
  const rightClassOf = new Map();
  const rightClass = records.map((record, right) => {
    const key = leftRows.map((row) => row.get(right) ?? 0).join(",");
    if (!rightClassOf.has(key)) rightClassOf.set(key, rightClassOf.size);
    return rightClassOf.get(key);
  });
  const leftClasses = leftClassOf.size;
  const rightClasses = rightClassOf.size;
  const classBytes = 2 * count + leftClasses * rightClasses;
  if (leftClasses > 255 || rightClasses > 255 || classBytes >= kerning.length * 12)
    return { kerning };
  const values = new Int8Array(leftClasses * rightClasses);
  rows.forEach((row, left) => {
    for (const [right, value] of row)
      values[leftClass[left] * rightClasses + rightClass[right]] = value;
  });
  return {
    kerning: [],
    kernClasses: { leftClass, rightClass, values: [...values], rightClasses, shift },
  };
}

// Every pair of baked glyphs the font kerns (legacy `kern` table or GPOS pair
// adjustment, whichever opentype.js resolves), in 1/16 px at this size, sorted
// by (left, right) for the runtime's binary search. Pairs that round to zero
// at this size are dropped: they would cost 12 bytes and change nothing.
function kerningPairsFor(font, codepoints, sourceGlyphs, scale) {
  const pairs = [];
  for (let i = 0; i < codepoints.length; i += 1) {
    const left = sourceGlyphs[i];
    if (!left || left.index === 0) continue;
    for (let j = 0; j < codepoints.length; j += 1) {
      const right = sourceGlyphs[j];
      if (!right || right.index === 0) continue;
      const value = font.getKerningValue(left, right);
      if (!value) continue;
      const adjustment16 = Math.round(value * scale * 16);
      if (adjustment16 !== 0)
        pairs.push({ left: codepoints[i], right: codepoints[j], adjustment16 });
    }
  }
  return pairs.sort((a, b) => a.left - b.left || a.right - b.right);
}

// Offline quantization of 8-bit supersampled coverage to the four levels of a
// 4-gray panel. Level 3 = full ink, level 0 = bare paper; the runtime maps a
// level back out as level * 85, so 3 -> 255 and 0 -> 0 exactly.
//
// The thresholds are deliberately NON-linear — 208/128/48, so bands of width
// 48/80/80/48 rather than an even quartering of the range at 64/128/192. They
// are the mirror image (in the coverage domain, coverage = 255 - luma) of the
// panel-side curve documented in targets/esp32-s3-epaper-1.54/main/display.cpp
// `grayLevelFromLuma`, and exist for the same reason: glyph rim pixels cluster
// near the extremes, so quarter-width outer bands snap almost every antialiased
// edge to solid ink or to nothing and small text reads as if it were 1-bit.
// Narrow outer bands and wide middle ones pull those rim pixels into the grey
// levels, which is the whole point of having them. It also lands close to
// round-to-nearest of the four output values (boundaries 42.5/127.5/212.5), so
// there is no systematic darkening or lightening across a stroke.
//
// Consequences worth stating explicitly:
//   - A fully covered interior pixel (255) is always level 3. Stems stay solid,
//     and are never dithered — there is no dithering here at all, ordered or
//     diffused. Dithering a glyph rim scatters every letter into speckle on a
//     4-level panel (same reasoning as `kDitherToPanel` in that display.cpp).
//   - Levels 1 and 2 are therefore reachable only from partial coverage, i.e.
//     they are reserved for edge/rim pixels by construction.
//   - The 48 floor drops coverage below ~19% instead of promoting it to level 1
//     (85/255 = 33%), so faint spill outside a stroke does not fatten it.
function quantizeCoverageToLevels(coverage, width, height) {
  const levels = new Uint8Array(width * height);
  for (let i = 0; i < coverage.length; i += 1) {
    const value = coverage[i];
    levels[i] = value >= 208 ? 3 : value >= 128 ? 2 : value >= 48 ? 1 : 0;
  }

  // Neighbourhood fixups, read from the pass above and written to a copy so the
  // result does not depend on scan order.
  const result = Uint8Array.from(levels);
  const levelAt = (x, y) =>
    x < 0 || y < 0 || x >= width || y >= height ? 0 : levels[y * width + x];
  const coverageAt = (x, y) =>
    x < 0 || y < 0 || x >= width || y >= height ? 0 : coverage[y * width + x];
  for (let y = 0; y < height; y += 1) {
    for (let x = 0; x < width; x += 1) {
      const index = y * width + x;
      // Stem solidity: a pixel enclosed by fully-inked neighbours is interior,
      // whatever rounding did to its own coverage. Forcing it to level 3 stops
      // rasterizer noise from punching grey pinholes down the middle of a stem.
      if (
        levels[index] >= 2 &&
        coverageAt(x - 1, y) >= 208 &&
        coverageAt(x + 1, y) >= 208 &&
        coverageAt(x, y - 1) >= 208 &&
        coverageAt(x, y + 1) >= 208
      ) {
        result[index] = 3;
        continue;
      }
      // Speckle removal: a faint pixel with no ink at all around it is a stray
      // dot off a curve tip, not a stroke. On four levels it reads as dirt.
      if (levels[index] !== 1) continue;
      let neighbours = 0;
      for (let dy = -1; dy <= 1; dy += 1) {
        for (let dx = -1; dx <= 1; dx += 1) {
          if (dx !== 0 || dy !== 0) neighbours += levelAt(x + dx, y + dy);
        }
      }
      if (neighbours === 0) result[index] = 0;
    }
  }
  return result;
}

// Pack 0..3 levels four to a byte, rows byte-aligned (stride = ceil(width / 4)).
// The leftmost pixel of a byte occupies the most significant bit pair, so a hex
// dump of a row reads left to right like the glyph does. Kept in sync with
// `RasterizedFont::coverage` in packages/engine/rasterized_font.cpp.
function packLevelsTo2Bit(levels, width, height) {
  const stride = (width + 3) >> 2;
  const packed = new Uint8Array(stride * height);
  for (let y = 0; y < height; y += 1) {
    for (let x = 0; x < width; x += 1) {
      const level = levels[y * width + x] & 0x3;
      packed[y * stride + (x >> 2)] |= level << ((3 - (x & 3)) * 2);
    }
  }
  return packed;
}

function rasterizeGlyph(cmds, bitmap, gw, gh, x0, y0) {
  const ss = glyphSupersample;
  const ssWidth = gw * ss;
  const ssHeight = gh * ss;
  const hires = new Uint8Array(ssWidth * ssHeight);
  const segments = pathCommandsToSegments(cmds, x0, y0);
  const maxEdgesPerRow = 128;
  const scanlines = new Float32Array(ssHeight * maxEdgesPerRow);
  // Each crossing's direction: +1 where the outline goes down the row, -1 up.
  const scanWinds = new Int8Array(ssHeight * maxEdgesPerRow);
  const scanCounts = new Int32Array(ssHeight);

  for (const [sx0, sy0, sx1, sy1] of segments) {
    const hsy0 = sy0 * ss;
    const hsy1 = sy1 * ss;
    const hsx0 = sx0 * ss;
    const hsx1 = sx1 * ss;
    const minRow = Math.max(0, Math.floor(Math.min(hsy0, hsy1)));
    const maxRow = Math.min(ssHeight - 1, Math.ceil(Math.max(hsy0, hsy1)));
    for (let row = minRow; row <= maxRow; row += 1) {
      const y = row + 0.5;
      if ((hsy0 <= y && hsy1 > y) || (hsy1 <= y && hsy0 > y)) {
        const pos = hsx0 + ((y - hsy0) / (hsy1 - hsy0)) * (hsx1 - hsx0);
        const count = scanCounts[row];
        if (count < maxEdgesPerRow) {
          scanlines[row * maxEdgesPerRow + count] = pos;
          scanWinds[row * maxEdgesPerRow + count] = hsy1 > hsy0 ? 1 : -1;
          scanCounts[row] = count + 1;
        }
      }
    }
  }

  for (let row = 0; row < ssHeight; row += 1) {
    const count = scanCounts[row];
    if (count < 2) continue;
    const base = row * maxEdgesPerRow;
    const crossings = [];
    for (let i = 0; i < count; i += 1)
      crossings.push([scanlines[base + i], scanWinds[base + i]]);
    crossings.sort((a, b) => a[0] - b[0]);
    // Nonzero winding, as fonts are drawn: a pixel is inside while the
    // crossings to its left don't cancel out. Pairing sorted crossings
    // (even-odd) left the overlap of two contours empty -- the square where
    // Outfit's 1 meets its flag, the crossing of its 4 -- a hole in the glyph.
    // Each span runs from where the winding leaves zero to where it returns.
    const edges = [];
    let winding = 0;
    for (const [pos, wind] of crossings) {
      const was = winding;
      winding += wind;
      if (was === 0 && winding !== 0) edges.push(pos);
      else if (was !== 0 && winding === 0) edges.push(pos);
    }
    for (let i = 0; i < edges.length - 1; i += 2) {
      // At 1:1 (no supersampling) ink a pixel only when its CENTER falls inside
      // the span — the standard 50% coverage rule — so glyphs keep their true
      // weight. Rounding the span outward (floor/ceil) fattens every stroke by
      // up to a pixel per side and reads as bold. Supersampled paths keep the
      // outward rounding: it's averaged away on downsample and avoids dropping
      // thin sub-pixel coverage.
      const left =
        ss === 1
          ? Math.max(0, Math.ceil(edges[i] - 0.5))
          : Math.max(0, Math.floor(edges[i]));
      const right =
        ss === 1
          ? Math.min(ssWidth - 1, Math.floor(edges[i + 1] - 0.5))
          : Math.min(ssWidth - 1, Math.ceil(edges[i + 1]));
      for (let col = left; col <= right; col += 1)
        hires[row * ssWidth + col] = 1;
    }
  }

  for (let py = 0; py < gh; py += 1) {
    for (let px = 0; px < gw; px += 1) {
      let sum = 0;
      for (let sy = 0; sy < ss; sy += 1) {
        for (let sx = 0; sx < ss; sx += 1)
          sum += hires[(py * ss + sy) * ssWidth + (px * ss + sx)];
      }
      bitmap[py * gw + px] = Math.round((sum / (ss * ss)) * 255);
    }
  }
}

function pathCommandsToSegments(cmds, x0, y0) {
  const segments = [];
  let curX = 0;
  let curY = 0;
  let startX = 0;
  let startY = 0;

  for (const cmd of cmds) {
    if (cmd.type === "M") {
      curX = cmd.x - x0;
      curY = cmd.y - y0;
      startX = curX;
      startY = curY;
    } else if (cmd.type === "L") {
      const endX = cmd.x - x0;
      const endY = cmd.y - y0;
      segments.push([curX, curY, endX, endY]);
      curX = endX;
      curY = endY;
    } else if (cmd.type === "C") {
      for (let s = 1; s <= 12; s += 1) {
        const t = s / 12;
        const mt = 1 - t;
        const endX =
          mt ** 3 * curX +
          3 * mt * mt * t * (cmd.x1 - x0) +
          3 * mt * t * t * (cmd.x2 - x0) +
          t ** 3 * (cmd.x - x0);
        const endY =
          mt ** 3 * curY +
          3 * mt * mt * t * (cmd.y1 - y0) +
          3 * mt * t * t * (cmd.y2 - y0) +
          t ** 3 * (cmd.y - y0);
        segments.push([curX, curY, endX, endY]);
        curX = endX;
        curY = endY;
      }
    } else if (cmd.type === "Q") {
      for (let s = 1; s <= 8; s += 1) {
        const t = s / 8;
        const mt = 1 - t;
        const endX =
          mt * mt * curX + 2 * mt * t * (cmd.x1 - x0) + t * t * (cmd.x - x0);
        const endY =
          mt * mt * curY + 2 * mt * t * (cmd.y1 - y0) + t * t * (cmd.y - y0);
        segments.push([curX, curY, endX, endY]);
        curX = endX;
        curY = endY;
      }
    } else if (cmd.type === "Z") {
      if (curX !== startX || curY !== startY)
        segments.push([curX, curY, startX, startY]);
      curX = startX;
      curY = startY;
    }
  }

  return segments;
}

function packGlyphAtlas(glyphs) {
  const padding = 1;
  const maxAtlasWidth = 512;
  let atlasWidth = 0;
  let curX = 0;
  let curY = 0;
  let maxRowHeight = 0;

  for (const glyph of glyphs) {
    if (curX + glyph.width + padding > maxAtlasWidth) {
      curX = 0;
      curY += maxRowHeight + padding;
      maxRowHeight = 0;
    }
    glyph.sourceX = curX;
    glyph.sourceY = curY;
    if (curX + glyph.width > atlasWidth) atlasWidth = curX + glyph.width;
    if (glyph.height > maxRowHeight) maxRowHeight = glyph.height;
    curX += glyph.width + padding;
  }

  return { atlasWidth, atlasHeight: curY + maxRowHeight };
}

function cppString(value) {
  return JSON.stringify(value);
}

function generatedHeader(fontCount, familyCount, options = {}) {
  const lines = [
    "#pragma once",
    "#define GEA_EMBEDDED_HAS_GENERATED_FONTS 1",
    '#include "graphics/font.h"',
    `#define GEA_EMBEDDED_FONT_COUNT ${fontCount}`,
    `#define GEA_EMBEDDED_FONT_FAMILY_COUNT ${familyCount}`,
  ];
  if (options.runtimeTtfFonts)
    lines.push("#define GEA_EMBEDDED_HAS_RUNTIME_TTF_FONTS 1");
  lines.push("");
  return lines.join("\n");
}

function fontFunctionNames() {
  if (!symbolPrefix) {
    return {
      namespaceOpen: "namespace gea::framework::graphics::generated {",
      namespaceClose: "}  // namespace gea::framework::graphics::generated",
      ensureLinked: "ensureLinked",
      lookupFont: "lookupFont",
      lookupFontForFamily: "lookupFontForFamily",
      lookupFontFamily: "lookupFontFamily",
      lookupFontFamilyName: "lookupFontFamilyName",
      lookupRuntimeTtfFontForFamily: "lookupRuntimeTtfFontForFamily",
      runtimeTtfDeclaredCodepoints: "runtimeTtfDeclaredCodepoints",
    };
  }
  return {
    namespaceOpen: "",
    namespaceClose: "",
    ensureLinked: `${symbolPrefix}_ensure_linked_fonts`,
    lookupFont: `${symbolPrefix}_lookup_font`,
    lookupFontForFamily: `${symbolPrefix}_lookup_font_for_family`,
    lookupFontFamily: `${symbolPrefix}_lookup_font_family`,
    lookupFontFamilyName: `${symbolPrefix}_lookup_font_family_name`,
    lookupRuntimeTtfFontForFamily: `${symbolPrefix}_lookup_runtime_ttf_font_for_family`,
    runtimeTtfDeclaredCodepoints: `${symbolPrefix}_runtime_ttf_declared_codepoints`,
  };
}

// A runtime TTF slot rasterizes from the face at layout time, so it is not
// limited to the characters a baked atlas holds -- but it can only cover the
// codepoints it is told about. Hand it the same set a baked atlas would get: the
// baseline plus every codepoint any `--gea-font-charset` or `unicode-range` names
// (printable ASCII is always covered, so it is left out).
let runtimeDeclaredCodepoints = [];

function collectRuntimeDeclaredCodepoints(tuples, fontFaces) {
  const codepoints = new Set(embeddedFontExtraCodepoints);
  for (const declared of fontFaces.codepoints.values())
    for (const codepoint of declared) codepoints.add(codepoint);
  for (const tuple of tuples)
    for (const codepoint of tuple.charset ?? []) codepoints.add(codepoint);
  return [...codepoints]
    .filter((codepoint) => codepoint > 0x7e)
    .sort((a, b) => a - b);
}

function emitRuntimeDeclaredCodepoints(lines, names) {
  const list = runtimeDeclaredCodepoints;
  lines.push(
    `static const int kRuntimeTtfDeclaredCodepoints[] = {${list.length > 0 ? list.map((cp) => `0x${cp.toString(16)}`).join(", ") : "0"}};`,
  );
  lines.push("");
  lines.push(`const int *${names.runtimeTtfDeclaredCodepoints}(int *count)`);
  lines.push("{");
  lines.push(`    if (count) *count = ${list.length};`);
  lines.push("    return kRuntimeTtfDeclaredCodepoints;");
  lines.push("}");
  lines.push("");
}

function emitEmptyFontLookup(lines, names) {
  lines.push(`void ${names.ensureLinked}()`);
  lines.push("{");
  lines.push("}");
  lines.push("");
  lines.push(
    `const gea::framework::graphics::RasterizedFontData *${names.lookupFont}(int fontId)`,
  );
  lines.push("{");
  lines.push("    (void)fontId;");
  lines.push("    return nullptr;");
  lines.push("}");
  lines.push("");
  lines.push(
    `const gea::framework::graphics::RasterizedFontData *${names.lookupFontForFamily}(int familyId, int sizePx)`,
  );
  lines.push("{");
  lines.push("    (void)familyId;");
  lines.push("    (void)sizePx;");
  lines.push("    return nullptr;");
  lines.push("}");
  lines.push("");
  lines.push(`int ${names.lookupFontFamily}(const char *family)`);
  lines.push("{");
  lines.push("    (void)family;");
  lines.push("    return -1;");
  lines.push("}");
  lines.push("");
  lines.push(`const char *${names.lookupFontFamilyName}(int familyId)`);
  lines.push("{");
  lines.push("    (void)familyId;");
  lines.push("    return nullptr;");
  lines.push("}");
  lines.push("");
}

function emitPackedFont(lines, font) {
  const ns = "gea::framework::graphics";
  const id = font.id;
  lines.push(`static const ${ns}::PackedGlyph font_glyphs_${id}[${font.glyphs.length}] = {`);
  for (const glyph of font.glyphs) {
    const offsetAdvance = ((glyph.advance16 << 20) | glyph.offset) >>> 0;
    lines.push(
      `    { 0x${offsetAdvance.toString(16)}u, ${glyph.width}, ${glyph.height}, ${glyph.bearingX}, ${glyph.bearingY} },  // U+${glyph.codepoint.toString(16).toUpperCase().padStart(4, "0")}`,
    );
  }
  lines.push("};");
  lines.push(`static const ${ns}::PackedGlyphRange font_ranges_${id}[${font.ranges.length}] = {`);
  for (const range of font.ranges)
    lines.push(`    { ${range.first}, ${range.count}, ${range.index} },`);
  lines.push("};");
  const fields = [
    `.id = ${id}`,
    `.sizePx = ${font.sizePx}`,
    `.lineHeight = ${font.lineHeight}`,
    `.ascender = ${font.ascender}`,
    `.descender = ${font.descender}`,
    `.glyphCount = ${font.glyphs.length}`,
    `.atlasWidth = ${font.atlasWidth}`,
    `.atlasHeight = 1`,
    `.atlas = ${font.atlasSymbol}`,
    `.atlasBits = 4`,
  ];
  if (font.kerning.length > 0) {
    lines.push(`static const ${ns}::FontKerningPair font_kerning_${id}[${font.kerning.length}] = {`);
    for (const pair of font.kerning)
      lines.push(`    { ${pair.left}, ${pair.right}, ${pair.adjustment16} },`);
    lines.push("};");
    fields.push(`.kerningCount = ${font.kerning.length}`, `.kerning = font_kerning_${id}`);
  }
  fields.push(
    `.packedGlyphs = font_glyphs_${id}`,
    `.packedRanges = font_ranges_${id}`,
    `.packedRangeCount = ${font.ranges.length}`,
  );
  const classes = font.kernClasses;
  if (classes) {
    const byteRows = (name, type, values) => {
      lines.push(`static const ${type} ${name}[${values.length}] = {`);
      for (let i = 0; i < values.length; i += 32)
        lines.push(`    ${values.slice(i, i + 32).join(", ")},`);
      lines.push("};");
    };
    byteRows(`font_kern_left_${id}`, "std::uint8_t", classes.leftClass);
    byteRows(`font_kern_right_${id}`, "std::uint8_t", classes.rightClass);
    byteRows(`font_kern_values_${id}`, "std::int8_t", classes.values);
    fields.push(
      `.kernLeftClass = font_kern_left_${id}`,
      `.kernRightClass = font_kern_right_${id}`,
      `.kernValues = font_kern_values_${id}`,
      `.kernRightClasses = ${classes.rightClasses}`,
      `.kernShift = ${classes.shift}`,
    );
  }
  lines.push(`static const RasterizedFontData font_data_${id} = { ${fields.join(", ")} };`);
  lines.push("");
}

function generatedCpp(fonts, families) {
  const names = fontFunctionNames();
  const lines = [
    '#include "gea_embedded_font_generated.h"',
    "#include <cstring>",
    "",
  ];
  if (names.namespaceOpen) {
    lines.push(names.namespaceOpen);
    lines.push("");
  } else {
    lines.push("using gea::framework::graphics::Glyph;");
    lines.push("using gea::framework::graphics::RasterizedFontData;");
    lines.push("");
  }

  if (fonts.length === 0) {
    emitEmptyFontLookup(lines, names);
    emitRuntimeDeclaredCodepoints(lines, names);
    if (names.namespaceClose) lines.push(names.namespaceClose);
    lines.push("");
    return lines.join("\n");
  }

  // Atlas bitmaps are the bulk of the font footprint and are frequently
  // byte-identical across isolated programs (same family + px size +
  // DPR). Naming each by a content hash and giving it weak (external) linkage —
  // instead of a per-app `static` symbol — lets the linker fold identical
  // copies into one, deduping the bundle with no runtime change. We dedup within
  // this TU too (a weak symbol can't be defined twice in one TU); `font_data`
  // points at the shared symbol either way.
  const atlasSymbols = new Map();
  const atlasEntries = [];
  for (const font of fonts) {
    const hash = createHash("sha1")
      .update(Buffer.from(font.atlasData))
      .digest("hex")
      .slice(0, 16);
    const symbol = `gea_font_atlas_${hash}`;
    font.atlasSymbol = symbol;
    if (atlasSymbols.has(hash)) continue;
    atlasSymbols.set(hash, symbol);
    atlasEntries.push({ symbol, data: font.atlasData });
  }
  const bundle = fileAssetBundle(appDir, outCpp, 'fonts', atlasEntries);
  if (bundle) lines.unshift('#include "platform/asset_bundle.h"');
  for (const { symbol, data } of atlasEntries) {
    if (bundle) {
      lines.push(`__attribute__((weak)) GEA_FILE_ASSET_BUFFER std::uint8_t ${symbol}[${Math.max(1, data.length)}];`);
      continue;
    }
    // `extern` + initializer: a namespace-scope `const` is internal by default,
    // and `weak` requires external linkage ("weak declaration must be public").
    lines.push(
      `extern __attribute__((weak)) const std::uint8_t ${symbol}[${data.length}] = {`,
    );
    for (let i = 0; i < data.length; i += 32) {
      const chunk = Array.from(
        data.slice(i, Math.min(i + 32, data.length)),
      );
      lines.push(
        `    ${chunk.map((byte) => `0x${byte.toString(16).padStart(2, "0")}`).join(", ")},`,
      );
    }
    lines.push("};");
    lines.push("");
  }
  if (bundle) lines.push(...fileAssetLoader(bundle, 'prepareFontAssets'));

  for (const font of fonts) {
    if (font.packed) {
      emitPackedFont(lines, font);
      continue;
    }
    // `atlasBits` defaults to 8 in RasterizedFontData, so an 8-bit atlas leaves
    // the trailing initializer off entirely and keeps this TU byte-identical to
    // what every board generated before 2-bit atlases existed.
    const atlasBitsInit = font.atlasBits === 8 ? "" : `, ${font.atlasBits}`;
    lines.push(
      `static const Glyph font_glyphs_${font.id}[${font.glyphs.length}] = {`,
    );
    for (const glyph of font.glyphs) {
      lines.push(
        `    { ${glyph.codepoint}, ${glyph.sourceX}, ${glyph.sourceY}, ${glyph.width}, ${glyph.height}, ${glyph.advance}, ${glyph.bearingX}, ${glyph.bearingY}${glyph.advance16 === undefined ? "" : `, ${glyph.advance16}`} },`,
      );
    }
    lines.push("};");
    lines.push("");

    const kerningCount = font.kerning?.length ?? 0;
    let importedFields = "";
    if (kerningCount > 0) {
        lines.push(
          `static const gea::framework::graphics::FontKerningPair font_kerning_${font.id}[${font.kerning.length}] = {`,
        );
        for (const pair of font.kerning)
          lines.push(
            `    { ${pair.left}, ${pair.right}, ${pair.adjustment16} },`,
          );
        lines.push("};");
    }
    const kerningFields = `${kerningCount}, ${kerningCount ? `font_kerning_${font.id}` : "nullptr"}`;
    if (font.importedBitmap)
      importedFields = `, 8, ${kerningFields}, true, ${font.fallbackCodepoint}`;
    else if (kerningCount > 0)
      importedFields = `, ${font.atlasBits}, ${kerningFields}`;
    lines.push(
      `static const RasterizedFontData font_data_${font.id} = { ${font.id}, ${font.sizePx}, ${font.lineHeight}, ${font.ascender}, ${font.descender}, ${font.glyphs.length}, font_glyphs_${font.id}, ${font.atlasWidth}, ${font.atlasHeight}, ${font.atlasSymbol}${font.importedBitmap || kerningCount > 0 ? importedFields : atlasBitsInit} };`,
    );
    lines.push("");
  }

  lines.push("struct GeneratedFontEntry {");
  lines.push("    int familyId;");
  lines.push("    const RasterizedFontData *font;");
  lines.push("};");
  lines.push("");
  lines.push("static const GeneratedFontEntry generated_fonts[] = {");
  for (const font of fonts)
    lines.push(`    { ${font.familyId}, &font_data_${font.id} },`);
  lines.push("};");
  lines.push("");
  lines.push("struct GeneratedFontFamily {");
  lines.push("    int id;");
  lines.push("    const char *name;");
  lines.push("};");
  lines.push("");
  lines.push("static const GeneratedFontFamily generated_families[] = {");
  for (const family of families)
    lines.push(`    { ${family.id}, ${cppString(family.name)} },`);
  lines.push("};");
  lines.push("");
  lines.push(`void ${names.ensureLinked}()`);
  lines.push("{");
  if (bundle) lines.push('    (void)prepareFontAssets();');
  lines.push("}");
  lines.push("");
  lines.push(
    `const gea::framework::graphics::RasterizedFontData *${names.lookupFont}(int fontId)`,
  );
  lines.push("{");
  if (bundle) lines.push('    if (!prepareFontAssets()) return nullptr;');
  lines.push("    for (const auto &entry : generated_fonts) {");
  lines.push(
    "        if (entry.font && entry.font->id == fontId) return entry.font;",
  );
  lines.push("    }");
  lines.push("    return nullptr;");
  lines.push("}");
  lines.push("");
  lines.push(
    `const gea::framework::graphics::RasterizedFontData *${names.lookupFontForFamily}(int familyId, int sizePx)`,
  );
  lines.push("{");
  if (bundle) lines.push('    if (!prepareFontAssets()) return nullptr;');
  lines.push("    const RasterizedFontData *best = nullptr;");
  lines.push("    int bestDiff = 2147483647;");
  lines.push("    for (const auto &entry : generated_fonts) {");
  lines.push(
    "        if (entry.familyId != familyId || !entry.font) continue;",
  );
  lines.push(
    "        int diff = sizePx > 0 ? entry.font->sizePx - sizePx : 0;",
  );
  lines.push("        if (diff < 0) diff = -diff;");
  lines.push("        if (diff < bestDiff) {");
  lines.push("            best = entry.font;");
  lines.push("            bestDiff = diff;");
  lines.push("        }");
  lines.push("    }");
  lines.push("    return best;");
  lines.push("}");
  lines.push("");
  lines.push(`int ${names.lookupFontFamily}(const char *family)`);
  lines.push("{");
  lines.push("    if (!family) return -1;");
  lines.push("    for (const auto &entry : generated_families) {");
  lines.push(
    "        if (std::strcmp(entry.name, family) == 0) return entry.id;",
  );
  lines.push("    }");
  lines.push("    return -1;");
  lines.push("}");
  lines.push("");
  lines.push(`const char *${names.lookupFontFamilyName}(int familyId)`);
  lines.push("{");
  lines.push("    for (const auto &entry : generated_families) {");
  lines.push("        if (entry.id == familyId) return entry.name;");
  lines.push("    }");
  lines.push("    return nullptr;");
  lines.push("}");
  lines.push("");
  emitRuntimeDeclaredCodepoints(lines, names);
  if (names.namespaceClose) lines.push(names.namespaceClose);
  lines.push("");
  return lines.join("\n");
}

function generatedRuntimeTtfCpp(runtimeFonts, families) {
  const names = fontFunctionNames();
  const lines = [
    '#include "gea_embedded_font_generated.h"',
    '#include "memory.h"',
    "#include <cstddef>",
    "#include <cstring>",
    "",
    'extern "C" int stbi_zlib_decode_buffer(char *obuffer, int olen, const char *ibuffer, int ilen);',
    "",
  ];
  if (names.namespaceOpen) {
    lines.push(names.namespaceOpen);
    lines.push("");
  } else {
    lines.push("using gea::framework::graphics::RasterizedFontData;");
    lines.push("");
  }

  for (const font of runtimeFonts) {
    const symbol = `gea_runtime_ttf_${font.id}`;
    const compressed = zlib.deflateSync(font.data, { level: 9 });
    font.byteSymbol = `${symbol}_deflated`;
    font.byteLengthSymbol = `${symbol}_deflated_len`;
    font.uncompressedLength = font.data.length;
    lines.push(
      `extern __attribute__((weak)) const std::uint8_t ${font.byteSymbol}[${compressed.length}] = {`,
    );
    for (let i = 0; i < compressed.length; i += 32) {
      const chunk = Array.from(
        compressed.slice(i, Math.min(i + 32, compressed.length)),
      );
      lines.push(
        `    ${chunk.map((byte) => `0x${byte.toString(16).padStart(2, "0")}`).join(", ")},`,
      );
    }
    lines.push("};");
    lines.push(
      `extern __attribute__((weak)) const unsigned long ${font.byteLengthSymbol} = ${compressed.length}UL;`,
    );
    lines.push(
      `extern __attribute__((weak)) const unsigned long ${symbol}_len = ${font.data.length}UL;`,
    );
    lines.push("");
  }

  lines.push("struct GeneratedFontFamily {");
  lines.push("    int id;");
  lines.push("    const char *name;");
  lines.push("};");
  lines.push("");
  lines.push("static const GeneratedFontFamily generated_families[] = {");
  for (const family of families)
    lines.push(`    { ${family.id}, ${cppString(family.name)} },`);
  lines.push("};");
  lines.push("");
  lines.push("struct RuntimeTtfFontEntry {");
  lines.push("    int familyId;");
  lines.push("    const std::uint8_t *compressedBytes;");
  lines.push("    const unsigned long *compressedLength;");
  lines.push("    unsigned long uncompressedLength;");
  lines.push("    std::uint8_t *decodedBytes;");
  lines.push("};");
  lines.push("");
  lines.push("static RuntimeTtfFontEntry runtime_ttf_fonts[] = {");
  for (const font of runtimeFonts) {
    lines.push(
      `    { ${font.familyId}, ${font.byteSymbol}, &${font.byteLengthSymbol}, ${font.uncompressedLength}UL, nullptr },`,
    );
  }
  lines.push("};");
  lines.push("");
  lines.push("std::uint8_t *decodeRuntimeTtfFont(RuntimeTtfFontEntry &entry)");
  lines.push("{");
  lines.push("    if (entry.decodedBytes) return entry.decodedBytes;");
  lines.push(
    "    if (!entry.compressedBytes || !entry.compressedLength || *entry.compressedLength == 0UL || entry.uncompressedLength == 0UL) return nullptr;",
  );
  lines.push(
    "    auto *decoded = static_cast<std::uint8_t *>(gea::framework::memory::Allocator::allocatePreferSpiram(entry.uncompressedLength, alignof(std::max_align_t)));",
  );
  lines.push("    if (!decoded) return nullptr;");
  lines.push(
    "    const int written = stbi_zlib_decode_buffer(reinterpret_cast<char *>(decoded),",
  );
  lines.push("        static_cast<int>(entry.uncompressedLength),");
  lines.push("        reinterpret_cast<const char *>(entry.compressedBytes),");
  lines.push("        static_cast<int>(*entry.compressedLength));");
  lines.push(
    "    if (written != static_cast<int>(entry.uncompressedLength)) {",
  );
  lines.push("        gea::framework::memory::Allocator::free(decoded);");
  lines.push("        return nullptr;");
  lines.push("    }");
  lines.push("    entry.decodedBytes = decoded;");
  lines.push("    return entry.decodedBytes;");
  lines.push("}");
  lines.push("");
  lines.push(`void ${names.ensureLinked}()`);
  lines.push("{");
  lines.push("}");
  lines.push("");
  lines.push(
    `const gea::framework::graphics::RasterizedFontData *${names.lookupFont}(int fontId)`,
  );
  lines.push("{");
  lines.push("    (void)fontId;");
  lines.push("    return nullptr;");
  lines.push("}");
  lines.push("");
  lines.push(
    `const gea::framework::graphics::RasterizedFontData *${names.lookupFontForFamily}(int familyId, int sizePx)`,
  );
  lines.push("{");
  lines.push("    (void)familyId;");
  lines.push("    (void)sizePx;");
  lines.push("    return nullptr;");
  lines.push("}");
  lines.push("");
  lines.push(`int ${names.lookupFontFamily}(const char *family)`);
  lines.push("{");
  lines.push("    if (!family) return -1;");
  lines.push("    for (const auto &entry : generated_families) {");
  lines.push(
    "        if (std::strcmp(entry.name, family) == 0) return entry.id;",
  );
  lines.push("    }");
  lines.push("    return -1;");
  lines.push("}");
  lines.push("");
  lines.push(`const char *${names.lookupFontFamilyName}(int familyId)`);
  lines.push("{");
  lines.push("    for (const auto &entry : generated_families) {");
  lines.push("        if (entry.id == familyId) return entry.name;");
  lines.push("    }");
  lines.push("    return nullptr;");
  lines.push("}");
  lines.push("");
  lines.push(
    `const std::uint8_t *${names.lookupRuntimeTtfFontForFamily}(int familyId, unsigned long *length)`,
  );
  lines.push("{");
  lines.push("    for (auto &entry : runtime_ttf_fonts) {");
  lines.push("        if (entry.familyId != familyId) continue;");
  lines.push("        if (length) *length = entry.uncompressedLength;");
  lines.push("        return decodeRuntimeTtfFont(entry);");
  lines.push("    }");
  lines.push("    if (length) *length = 0UL;");
  lines.push("    return nullptr;");
  lines.push("}");
  lines.push("");
  emitRuntimeDeclaredCodepoints(lines, names);
  if (names.namespaceClose) lines.push(names.namespaceClose);
  lines.push("");
  return lines.join("\n");
}

// These TUs are megabytes of generated byte arrays that no human reads, and
// clang-format is quadratic enough on them to cost minutes of CPU on a first
// build (15 CPU-minutes on a 2.8 MB asset TU, on every fresh clone and every
// CI runner, because the stamp below only helps a machine that already paid
// it once). Formatting is therefore opt-in: set GEATSC_FORMAT_CPP=1 when the
// generated output is being read by a person.
const CPP_FORMAT_EXTENSIONS = /\.(?:c|cc|cpp|cxx|m|mm|h|hh|hpp|hxx)$/i;
const CPP_FORMAT_STYLE =
  "{BasedOnStyle: LLVM, SortIncludes: false, ColumnLimit: 160}";
let clangFormatUnavailable = false;

function formatCppSourceIfNeeded(filePath, contents) {
  if (!CPP_FORMAT_EXTENSIONS.test(filePath)) return contents;
  if (process.env.GEATSC_FORMAT_CPP !== "1") return contents;
  if (clangFormatUnavailable) return contents;
  const clangFormat = process.env.CLANG_FORMAT || "clang-format";
  try {
    return execFileSync(
      clangFormat,
      [`--style=${CPP_FORMAT_STYLE}`, `--assume-filename=${filePath}`],
      {
        input: contents,
        encoding: "utf8",
        maxBuffer: 512 * 1024 * 1024,
      },
    );
  } catch (error) {
    if (error?.code === "ENOENT") {
      clangFormatUnavailable = true;
      process.stderr.write(
        "generate-gea-embedded-fonts: clang-format not found; generated C++ will be written unformatted\n",
      );
      return contents;
    }
    throw error;
  }
}

// clang-format on a multi-megabyte generated font TU costs seconds, and the
// result is thrown away on every build where the font set did not change (the
// common case: the .cpp is regenerated byte-identically). Formatting BEFORE
// comparing paid that cost unconditionally.
//
// The invariant "what lands on disk is formatted" is preserved by proving the
// formatter cannot produce anything new, not by skipping it: a sidecar stamp
// records the hash of the UNFORMATTED input, the hash of the formatted bytes
// that input produced, and the formatter identity (binary + version + style).
// When the current input hashes to the recorded raw hash, the formatter is the
// same, and the file on disk still hashes to the recorded formatted hash, then
// re-running clang-format would reproduce exactly the bytes already there.
// Anything else (missing or stale stamp, edited file, different clang-format)
// falls back to the original format-then-compare path.
const FORMAT_STAMP_VERSION = 1;
let clangFormatIdentity;

function sha256(value) {
  return createHash("sha256")
    .update(value, typeof value === "string" ? "utf8" : undefined)
    .digest("hex");
}

function formatterIdentity() {
  if (clangFormatIdentity !== undefined) return clangFormatIdentity;
  const clangFormat = process.env.CLANG_FORMAT || "clang-format";
  try {
    const version = execFileSync(clangFormat, ["--version"], {
      encoding: "utf8",
    }).trim();
    clangFormatIdentity = `${clangFormat} ${version} ${CPP_FORMAT_STYLE}`;
  } catch {
    clangFormatIdentity = "";
  }
  return clangFormatIdentity;
}

function formatStampPath(filePath) {
  return path.join(
    path.dirname(filePath),
    `.${path.basename(filePath)}.fmtstamp`,
  );
}

function writeFileIfChanged(filePath, contents) {
  const formats =
    CPP_FORMAT_EXTENSIONS.test(filePath) &&
    process.env.GEATSC_FORMAT_CPP === "1" &&
    !clangFormatUnavailable;
  if (!formats) {
    if (
      fs.existsSync(filePath) &&
      fs.readFileSync(filePath, "utf8") === contents
    )
      return false;
    fs.mkdirSync(path.dirname(filePath), { recursive: true });
    fs.writeFileSync(filePath, contents);
    return true;
  }

  const stampPath = formatStampPath(filePath);
  const rawHash = sha256(contents);
  const identity = formatterIdentity();
  if (identity) {
    let stamp;
    try {
      stamp = JSON.parse(fs.readFileSync(stampPath, "utf8"));
    } catch {
      stamp = undefined;
    }
    if (
      stamp?.version === FORMAT_STAMP_VERSION &&
      stamp.raw === rawHash &&
      stamp.identity === identity
    ) {
      try {
        if (sha256(fs.readFileSync(filePath)) === stamp.formatted) return false;
      } catch {
        // fall through and format
      }
    }
  }

  const formattedContents = formatCppSourceIfNeeded(filePath, contents);
  const changed =
    !fs.existsSync(filePath) ||
    fs.readFileSync(filePath, "utf8") !== formattedContents;
  if (changed) {
    fs.mkdirSync(path.dirname(filePath), { recursive: true });
    fs.writeFileSync(filePath, formattedContents);
  }
  if (identity) {
    try {
      fs.writeFileSync(
        stampPath,
        JSON.stringify({
          version: FORMAT_STAMP_VERSION,
          raw: rawHash,
          formatted: sha256(formattedContents),
          identity,
        }),
      );
    } catch {
      // a stamp we cannot write only costs the next build the formatting pass
    }
  }
  return changed;
}

function familiesNamedByBuild(fontFaces) {
  const text = findCssFiles(cssDir, /\.(?:css|js)$/)
    .map((file) => {
      const source = fs.readFileSync(file, "utf8");
      return file.endsWith(".css")
        ? stripCssComments(source).replace(/@font-face\s*\{[^}]*\}/gi, "")
        : source;
    })
    .join("\n");
  return [...fontFaces.keys()].filter((family) =>
    new RegExp(
      `(?:^|[\\s"'\`,:(])${family.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")}\\s*(?:$|["'\`,;)}!\\\\])`,
      "m",
    ).test(text),
  );
}

async function writeGeneratedFonts() {
  const fontFaces = await collectSourceFontFaces();
  const defaultFamily = defaultFontFace?.slice(0, defaultFontFace.indexOf("="));
  if (defaultFamily && !fontFaces.has(defaultFamily))
    fontFaces.set(
      defaultFamily,
      path.resolve(defaultFontFace.slice(defaultFamily.length + 1)),
    );
  const tuples = collectUsedFontTuples(fontFaces);
  runtimeDeclaredCodepoints = collectRuntimeDeclaredCodepoints(tuples, fontFaces);
  // Runtime fonts are selected at actual layout time, including CSS variables
  // and programmatic styles with no statically discoverable family/size tuple.
  // Keep every declared local face whose family the built CSS (outside
  // @font-face) or JS names anywhere; raster-only builds retain their existing
  // tuple-pruned size/charset policy.
  const familyNames = runtimeTtfFonts
    ? [...familiesNamedByBuild(fontFaces)].sort()
    : [...new Set(tuples.map((tuple) => tuple.family))].sort();
  if (defaultFamily && !familyNames.includes(defaultFamily))
    familyNames.push(defaultFamily);
  if (defaultFamily) {
    familyNames.splice(familyNames.indexOf(defaultFamily), 1);
    familyNames.unshift(defaultFamily);
  }
  const families = familyNames.map((name, id) => ({ id, name }));
  const familyIds = new Map(families.map((family) => [family.name, family.id]));

  let fonts = [];
  let runtimeFonts = [];
  if (runtimeTtfFonts) {
    runtimeFonts = families.map((family) => {
      const fontPath = fontFaces.get(family.name);
      if (!fontPath)
        fail(`missing @font-face src for font family ${family.name}`);
      return {
        id: family.id,
        familyId: family.id,
        family: family.name,
        data: fs.readFileSync(fontPath),
      };
    });
  } else if (tuples.length > 0) {
    const opentype = loadOpentype();
    let fontId = 0;
    fonts = tuples.map((tuple) => {
      const fontPath = fontFaces.get(tuple.family);
      if (!fontPath)
        fail(`missing @font-face src for font family ${tuple.family}`);
      const embedded = fontFaces.embeddedSources.get(tuple.family);
      if (embedded) {
        return buildBitmapFont(
          loadBitmapFontSource(embedded),
          { ...tuple, id: fontId++, familyId: familyIds.get(tuple.family) },
          packGlyphAtlas,
        );
      }
      return rasterizeFont(
        opentype,
        fontPath,
        tuple.family,
        familyIds.get(tuple.family),
        tuple.sizePx,
        fontId++,
        tuple.charset,
        fontFaces.codepoints.get(tuple.family),
      );
    });
  }

  writeFileIfChanged(
    outH,
    generatedHeader(fonts.length, families.length, { runtimeTtfFonts }),
  );
  writeFileIfChanged(
    outCpp,
    runtimeTtfFonts
      ? generatedRuntimeTtfCpp(runtimeFonts, families)
      : generatedCpp(fonts, families),
  );
}

writeGeneratedFonts();
