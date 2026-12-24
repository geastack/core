import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import vm from "node:vm";
import test from "node:test";
import { fileAssetBundle, fileAssetLoader } from "../scripts/gea-file-asset-bundle.mjs";

import {
  buildBitmapFont,
  loadBitmapFontSource,
} from "../scripts/bitmap-font-source.mjs";

const root = path.resolve(
  path.dirname(fileURLToPath(import.meta.url)),
  "../../..",
);
// The fixture is an example app from geastack/examples: the app project the
// tests run from (see native-test-common.sh), or a checkout next to core.
const app = [process.cwd(), path.resolve(root, "../examples")]
  .map((project) => path.join(project, "apps/m5-stopwatch"))
  .find((dir) => fs.existsSync(path.join(dir, "package.json")));
if (!app) {
  console.error(
    "SKIP: needs geastack/examples (apps/m5-stopwatch); run from an examples checkout or clone it next to core",
  );
  process.exit(0);
}
const script = path.join(
  root,
  "packages/core/scripts/generate-gea-embedded-fonts.mjs",
);

function generator(source) {
  source = source
    .replace(/^import[\s\S]*?from\s+['"][^'"]+['"];?\s*\n/gm, "")
    .replaceAll(
      "import.meta.url",
      JSON.stringify(new URL(`file://${script}`).href),
    )
    .replace(/writeGeneratedFonts\(\);?\s*$/, "");
  const context = vm.createContext({
    fs,
    path,
    process: {
      ...process,
      argv: [
        "node",
        script,
        "--app-dir",
        app,
        "--css-dir",
        app,
        "--out-cpp",
        "/dev/stdout",
        "--out-h",
        "/dev/null",
      ],
    },
    Buffer,
    Uint8Array,
    createHash,
    createRequire,
    fileURLToPath,
    execFileSync,
    buildBitmapFont,
    loadBitmapFontSource,
    fileAssetBundle,
    fileAssetLoader,
    console,
  });

  vm.runInContext(
    `${source}\nglobalThis.api = { rasterizeFont, generatedCpp, packGlyphAtlas, collectSourceFontFaces, collectUsedFontTuples };`,
    context,
  );

  return context.api;
}

const current = generator(fs.readFileSync(script, "utf8"));

test("packed TTF fonts decode to the HEAD wide font: boxes, advances, 4-bit coverage", () => {
  const previous = generator(
    execFileSync(
      "git",
      ["show", "HEAD:packages/core/scripts/generate-gea-embedded-fonts.mjs"],
      { cwd: root, encoding: "utf8" },
    ),
  );
  const opentype = createRequire(import.meta.url)("opentype.js");
  const fontPath = path.join(app, "assets/Montserrat-Medium.ttf");
  const charset = new Set(
    Array.from("AV 2000/1/28 FRI", (character) => character.codePointAt(0)),
  );
  const oldFont = previous.rasterizeFont(opentype, fontPath, "Montserrat", 0, 24, 0, charset);
  const newFont = current.rasterizeFont(opentype, fontPath, "Montserrat", 0, 24, 0, charset);
  const wide = (font) => !font.packed;
  assert.equal(newFont.packed, true, "a 24px face bakes in the packed form");
  assert.equal(newFont.atlasBits, 4);
  for (const key of ["sizePx", "lineHeight", "ascender", "descender"])
    assert.equal(newFont[key], oldFont[key], key);
  // HEAD may itself be packed once this lands; decode both through one reader.
  const coverageOf = (font, glyph, row, col) => {
    if (wide(font)) return font.atlasData[(glyph.sourceY + row) * font.atlasWidth + glyph.sourceX + col];
    const byte = font.atlasData[glyph.offset + row * ((glyph.width + 1) >> 1) + (col >> 1)];
    return ((col & 1) ? byte & 15 : byte >> 4) * 17;
  };
  const advanceOf = (font, glyph) => (wide(font) ? glyph.advance : (glyph.advance16 + 8) >> 4);
  for (const oldGlyph of oldFont.glyphs) {
    const glyph = newFont.glyphs.find((candidate) => candidate.codepoint === oldGlyph.codepoint);
    assert.ok(glyph, `U+${oldGlyph.codepoint.toString(16)} is baked`);
    for (const key of ["width", "height", "bearingX", "bearingY"])
      assert.equal(glyph[key], oldGlyph[key], `${key} of U+${oldGlyph.codepoint.toString(16)}`);
    assert.equal(advanceOf(newFont, glyph), advanceOf(oldFont, oldGlyph), `advance of U+${oldGlyph.codepoint.toString(16)}`);
    for (let row = 0; row < glyph.height; row += 1)
      for (let col = 0; col < glyph.width; col += 1)
        assert.ok(
          Math.abs(coverageOf(newFont, glyph, row, col) - coverageOf(oldFont, oldGlyph, row, col)) <= 8,
          `coverage of U+${oldGlyph.codepoint.toString(16)} at ${col},${row} stays within one 4-bit step`,
        );
  }
  assert.ok(newFont.kernClasses || newFont.kerning.length > 0, "Montserrat A-V is kerned");
});

test("source bitmap atlas preserves every source glyph byte, metrics and pair adjustment", () => {
  for (const name of [
    "factory-montserrat.json",
    "factory-maple.json",
    "factory-commissioner.json",
    "factory-montserrat-semibold.json",
  ]) {
    const source = loadBitmapFontSource(path.join(app, "assets", name));

    for (const face of source.fonts) {
      const built = buildBitmapFont(
        source,
        { id: 0, family: source.family, familyId: 0, sizePx: face.sizePx },
        current.packGlyphAtlas,
      );

      for (const item of face.glyphs) {
        const glyph = built.glyphs.find(
          (value) => value.codepoint === item.codepoint,
        );
        const coverage = [];

        for (let row = 0; row < glyph.height; row++) {
          for (let col = 0; col < glyph.width; col++) {
            coverage.push(
              built.atlasData[
                (glyph.sourceY + row) * built.atlasWidth + glyph.sourceX + col
              ],
            );
          }
        }

        assert.deepEqual(
          Buffer.from(coverage),
          Buffer.from(item.coverage, "base64"),
        );
        assert.equal(glyph.advance16, item.advance16);
        assert.equal(glyph.bearingY, item.bearingY);
      }

      assert.equal(built.lineHeight, face.lineHeight);
      assert.equal(built.ascender, face.ascender);
      assert.equal(built.fallbackCodepoint, face.fallbackCodepoint);
      assert.equal(built.kerning.length, face.kerning.length);
    }
  }
});

test("bitmap source fails closed for unavailable sizes, malformed coverage and duplicate pairs", () => {
  const source = loadBitmapFontSource(
    path.join(app, "assets/factory-commissioner.json"),
  );
  const tuple = { id: 0, family: "Commissioner", familyId: 0, sizePx: 64 };

  assert.throws(
    () =>
      buildBitmapFont(source, { ...tuple, sizePx: 63 }, current.packGlyphAtlas),
    /exact/,
  );
  const corrupt = structuredClone(source);

  corrupt.fonts[0].glyphs[0].coverage = "AAAA";
  assert.throws(
    () => buildBitmapFont(corrupt, tuple, current.packGlyphAtlas),
    /length/,
  );
  const duplicate = structuredClone(source);

  duplicate.fonts[0].kerning = [
    { left: 48, right: 49, adjustment16: -4 },
    { left: 48, right: 49, adjustment16: -4 },
  ];
  assert.throws(
    () => buildBitmapFont(duplicate, tuple, current.packGlyphAtlas),
    /Duplicate/,
  );
});

// The app draws its text from the TTFs; its bitmap atlases stay as fixtures.
const atlases = new Map([
  ["Montserrat", "factory-montserrat.json"],
  ["Maple", "factory-maple.json"],
  ["Commissioner", "factory-commissioner.json"],
  ["MontserratBold", "factory-montserrat-semibold.json"],
]);

test("actual application font tuples resolve exact source sizes with generated fixed-point metadata", async () => {
  const faces = await current.collectSourceFontFaces();
  const tuples = current.collectUsedFontTuples(faces);
  const fonts = tuples.map((tuple, id) =>
    buildBitmapFont(
      loadBitmapFontSource(path.join(app, "assets", atlases.get(tuple.family))),
      { ...tuple, id, familyId: 0 },
      current.packGlyphAtlas,
    ),
  );
  const cpp = current.generatedCpp(fonts, [{ id: 0, name: "Imported" }]);

  assert.equal(fonts.length, 16);
  assert.ok(fonts.every((font) => font.importedBitmap));
  assert.match(cpp, /FontKerningPair font_kerning_/);
  assert.match(cpp, /true, 65533/);
});
