import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import zlib from 'node:zlib'
import { fileURLToPath } from 'node:url'

const testDir = path.dirname(fileURLToPath(import.meta.url))
const repoRoot = path.resolve(testDir, '../../..')
const tempRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'gea-font-generator-'))

// The app this generates for is built here, out of this package's own font:
// all it needs from an app is one @font-face naming a real TTF.
const appDir = path.join(tempRoot, 'app')
fs.mkdirSync(path.join(appDir, 'fonts'), { recursive: true })
fs.copyFileSync(
  path.join(testDir, 'website/fonts/bebas-neue-400.ttf'),
  path.join(appDir, 'fonts/bebas-neue-400.ttf'),
)
fs.writeFileSync(
  path.join(appDir, 'fonts.css'),
  "@font-face {\n  font-family: 'Bebas Neue';\n  src: url('./fonts/bebas-neue-400.ttf');\n}\n",
)

const cssDir = path.join(tempRoot, 'css')
const outCpp = path.join(tempRoot, 'gea_embedded_font_generated.cpp')
const outH = path.join(tempRoot, 'gea_embedded_font_generated.h')
process.on('exit', () => fs.rmSync(tempRoot, { recursive: true, force: true }))

fs.mkdirSync(cssDir, { recursive: true })
fs.writeFileSync(path.join(cssDir, 'styles.css'), `
.fallback {
  font-family: 'Bebas Neue';
}

.exact {
  font-family: 'Bebas Neue';
  font-size: 20px;
}

.fluid {
  font-family: 'Bebas Neue';
  font-size: 1vmax;
}
`)

execFileSync(process.execPath, [
  path.join(repoRoot, 'packages/core/scripts/generate-gea-embedded-fonts.mjs'),
  '--app-dir', appDir,
  '--css-dir', cssDir,
  '--out-cpp', outCpp,
  '--out-h', outH,
  '--viewport-width', '200',
  '--viewport-width', '720',
  '--viewport-height', '200',
  '--viewport-height', '1440',
  '--device-pixel-ratio', '1.5',
  '--device-pixel-ratio', '2',
], { cwd: appDir, stdio: 'pipe' })

const generated = fs.readFileSync(outCpp, 'utf8')
const sizes = [...generated.matchAll(/font_data_\d+\s*=\s*\{\s*(?:\.id = )?\d+,\s*(?:\.sizePx = )?(\d+),/g)].map((match) => Number(match[1]))

assert.deepEqual(
  sizes,
  [2, 14, 24, 30, 32, 40],
  'font generator should bake paired viewport sizes and DPR-scaled CSS px defaults',
)
assert.equal(sizes.includes(7), false, 'paired viewport generation must not synthesize 720x200 vmax')
assert.equal(sizes.includes(16), false, 'default CSS 16px font size must be scaled by DPR')
for (const codepoint of [0x2014, 0x2019, 0x2026, 0x2039, 0x203a, 0x2190, 0x2192, 0x21bb]) {
  assert.match(generated, new RegExp(`U\\+${codepoint.toString(16).toUpperCase().padStart(4, '0')}\\b`), `font atlas should include U+${codepoint.toString(16).toUpperCase()}`)
}

// A display size's atlas can be narrowed to the characters its text is made of,
// but only while every rule that names that size agrees -- one that doesn't
// takes the atlas back to the baseline, because the atlas is shared.
const charsetDir = path.join(tempRoot, 'charset-css')
const charsetCpp = path.join(tempRoot, 'charset.cpp')
const charsetH = path.join(tempRoot, 'charset.h')
fs.mkdirSync(charsetDir, { recursive: true })
fs.writeFileSync(
  path.join(charsetDir, 'styles.css'),
  `
.body {
  font-family: 'Bebas Neue';
  font-size: 10px;
}

.display {
  font-family: 'Bebas Neue';
  font-size: 50px;
  --gea-font-charset: '0123456789\\2014';
}

.shared {
  font-family: 'Bebas Neue';
  font-size: 60px;
  --gea-font-charset: 'AB';
}

.shared-widened {
  font-family: 'Bebas Neue';
  font-size: 60px;
}
`,
)

execFileSync(
  process.execPath,
  [
    path.join(repoRoot, 'packages/core/scripts/generate-gea-embedded-fonts.mjs'),
    '--app-dir', appDir,
    '--css-dir', charsetDir,
    '--out-cpp', charsetCpp,
    '--out-h', charsetH,
    '--device-pixel-ratio', '2',
  ],
  { cwd: appDir, stdio: 'pipe' },
)

const charsetGenerated = fs.readFileSync(charsetCpp, 'utf8')
const glyphCounts = new Map(
  [...charsetGenerated.matchAll(/font_glyphs_(\d+)\[(\d+)\]/g)].map((match) => [Number(match[1]), Number(match[2])]),
)
const atlasGlyphCounts = new Map(
  [...charsetGenerated.matchAll(/font_data_(\d+)\s*=\s*\{\s*(?:\.id = )?\d+,\s*(?:\.sizePx = )?(\d+),/g)].map((match) => [
    Number(match[2]),
    glyphCounts.get(Number(match[1])),
  ]),
)

// Printable ASCII plus the punctuation the baseline adds.
const baselineGlyphCount = 0x7e - 0x20 + 1 + 31
assert.equal(atlasGlyphCounts.get(20), baselineGlyphCount, 'a size with no charset bakes the whole baseline')
// Runtime measurement labels and controls use these outside literal CSS text.
// Counting alone would miss a same-sized replacement of the required glyphs.
const baselineFontId = [...charsetGenerated.matchAll(/font_data_(\d+)\s*=\s*\{\s*(?:\.id = )?\d+,\s*(?:\.sizePx = )?(\d+),/g)]
  .find((match) => Number(match[2]) === 20)[1]
const baselineGlyphTable = charsetGenerated.match(
  new RegExp(`font_glyphs_${baselineFontId}\\[\\d+\\] = \\{([\\s\\S]*?)\\n\\};`),
)[1]
for (const codepoint of [0x00b5, 0x00b7, 0x2212]) {
  assert.match(baselineGlyphTable, new RegExp(`U\\+${codepoint.toString(16).toUpperCase().padStart(4, '0')}\\b`), `baseline keeps UI codepoint ${codepoint}`)
}
// The ten digits, the escaped em dash, and the space and `?` every atlas keeps.
assert.equal(atlasGlyphCounts.get(100), 13, 'a charset narrows its own atlas, honouring CSS escapes')
assert.equal(atlasGlyphCounts.get(120), baselineGlyphCount, 'one rule without a charset widens the shared atlas back')

// A face's `unicode-range` adds the characters the font has to every atlas that
// names no charset of its own. This font has both letters s with a cedilla and no
// Cyrillic.
const rangeApp = path.join(tempRoot, 'range-app')
const rangeCss = path.join(tempRoot, 'range-css')
fs.mkdirSync(rangeApp, { recursive: true })
fs.mkdirSync(rangeCss, { recursive: true })
const generateRange = (unicodeRange, ...options) => {
  fs.writeFileSync(
    path.join(rangeApp, 'fonts.css'),
    `@font-face { font-family: 'Bebas Neue'; src: url('../app/fonts/bebas-neue-400.ttf'); unicode-range: ${unicodeRange} }`,
  )
  const cpp = path.join(tempRoot, 'range.cpp')
  execFileSync(process.execPath, [
    path.join(repoRoot, 'packages/core/scripts/generate-gea-embedded-fonts.mjs'),
    '--app-dir', rangeApp, '--css-dir', rangeCss, '--out-cpp', cpp, '--out-h', path.join(tempRoot, 'range.h'),
    '--viewport-width', '200', '--viewport-height', '200', '--device-pixel-ratio', '1', ...options,
  ], { cwd: rangeApp, stdio: 'pipe' })
  return fs.readFileSync(cpp, 'utf8')
}
fs.writeFileSync(path.join(rangeCss, 'styles.css'), `
.title { font-family: 'Bebas Neue'; font-size: 30px }
.clock { font-family: 'Bebas Neue'; font-size: 60px; --gea-font-charset: '0123456789:' }
`)
const rangeGlyphCounts = (source) =>
  [...source.matchAll(/font_glyphs_\d+\[(\d+)\]/g)].map((match) => Number(match[1])).sort((a, b) => a - b)
assert.deepEqual(
  rangeGlyphCounts(generateRange('U+0020-007E, U+015E-015F, U+04??')),
  [13, baselineGlyphCount + 2],
  'unicode-range adds the letters the font has, and leaves a closed charset alone',
)
assert.match(
  generateRange('U+15F', '--runtime-ttf-fonts').match(/kRuntimeTtfDeclaredCodepoints\[\] = \{([^}]*)\}/)[1],
  /\b0x15f\b/,
  'a runtime font is told about its unicode-range',
)
assert.throws(() => generateRange('U+0200-0100'), /invalid unicode-range/)

// Media queries are evaluated against the board. On a 135x240 panel at DPR 1.5
// (a 90x160 CSS viewport) the desktop 40px of `.key` is overridden by the
// narrow branch's 20px, so only 30 device px is baked for it. The wide branch
// cannot match and bakes nothing. A condition the generator cannot evaluate
// (`monochrome`) may apply, so its size is kept alongside.
const mediaDir = path.join(tempRoot, 'media-css')
const mediaCpp = path.join(tempRoot, 'media.cpp')
const mediaH = path.join(tempRoot, 'media.h')
fs.mkdirSync(mediaDir, { recursive: true })
fs.writeFileSync(
  path.join(mediaDir, 'styles.css'),
  `
.key { font-family: 'Bebas Neue'; font-size: 40px; }
.label { font-family: 'Bebas Neue'; font-size: 12px; }
.strong { font-family: 'Bebas Neue'; font-size: 16px !important; }
@media (max-width: 140px) {
  .key { font-size: 20px; }
  .strong { font-size: 10px; }
}
@media (min-width: 600px) {
  .label { font-size: 44px; }
}
@media (monochrome) {
  .label { font-size: 14px; }
}
`,
)
execFileSync(
  process.execPath,
  [
    path.join(repoRoot, 'packages/core/scripts/generate-gea-embedded-fonts.mjs'),
    '--app-dir', appDir,
    '--css-dir', mediaDir,
    '--out-cpp', mediaCpp,
    '--out-h', mediaH,
    '--viewport-width', '135',
    '--viewport-height', '240',
    '--device-pixel-ratio', '1.5',
  ],
  { cwd: appDir, stdio: 'pipe' },
)
const mediaSizes = [...fs.readFileSync(mediaCpp, 'utf8').matchAll(/font_data_\d+\s*=\s*\{\s*(?:\.id = )?\d+,\s*(?:\.sizePx = )?(\d+),/g)]
  .map((match) => Number(match[1]))
assert.deepEqual(
  mediaSizes,
  [18, 21, 24, 30],
  'a size overridden by a matching media branch, or behind a non-matching one, bakes no atlas; !important holds',
)
console.log('Embedded font generator media cascade passed')

// Runtime TTF builds keep a declared face only when the built CSS (outside
// @font-face) or JS names its family; the default family is always kept.
const runtimeApp = path.join(tempRoot, 'runtime-app')
const runtimeBuild = path.join(tempRoot, 'runtime-build')
fs.mkdirSync(path.join(runtimeApp, 'fonts'), { recursive: true })
fs.mkdirSync(runtimeBuild, { recursive: true })
fs.copyFileSync(path.join(appDir, 'fonts/bebas-neue-400.ttf'), path.join(runtimeApp, 'fonts/face.ttf'))
const faces = ['Styled', 'Inline', 'Space Mono', 'Space Mono B', 'Unused']
  .map((family) => `@font-face { font-family: '${family}'; src: url('./fonts/face.ttf'); }`)
  .join('\n')
fs.writeFileSync(path.join(runtimeApp, 'fonts.css'), faces)
fs.writeFileSync(path.join(runtimeBuild, 'index.css'), `${faces}\n.a { font-family: "Styled", sans-serif; }\n.b { font: 12px Space Mono B; }\n`)
fs.writeFileSync(path.join(runtimeBuild, 'index.js'), `h('span', { style: { fontFamily: 'Inline' } }, 'Unusedly');\n`)
const runtimeCpp = path.join(tempRoot, 'runtime.cpp')
execFileSync(
  process.execPath,
  [
    path.join(repoRoot, 'packages/core/scripts/generate-gea-embedded-fonts.mjs'),
    '--app-dir', runtimeApp,
    '--css-dir', runtimeBuild,
    '--out-cpp', runtimeCpp,
    '--out-h', path.join(tempRoot, 'runtime.h'),
    '--runtime-ttf-fonts',
    '--default-font-face', `Default=${path.join(runtimeApp, 'fonts/face.ttf')}`,
  ],
  { cwd: runtimeApp, stdio: 'pipe' },
)
assert.deepEqual(
  [...fs.readFileSync(runtimeCpp, 'utf8').matchAll(/\{ (\d+), "([^"]+)" \},/g)].map((match) => match[2]),
  ['Default', 'Inline', 'Space Mono B', 'Styled'],
  'runtime fonts are the default family plus the families the build names',
)

// Kerning: a kerned face bakes its pairs (1/16 px, sorted) and a 1/16 px
// advance per glyph, which the runtime needs before it applies any pair. A
// charset with no kerned pair stays byte-for-byte what it was: 8-field glyphs,
// no table. Inline JSX font sizes come from the build IR next to the CSS.
const kernDir = path.join(tempRoot, 'kern-css')
const kernCpp = path.join(tempRoot, 'kern.cpp')
fs.mkdirSync(kernDir, { recursive: true })
fs.writeFileSync(path.join(kernDir, 'styles.css'), `
.kerned { font-family: 'Bebas Neue'; font-size: 40px; --gea-font-charset: 'AVTo'; }
.plain { font-family: 'Bebas Neue'; font-size: 30px; --gea-font-charset: '01'; }
.inherits { font-family: 'Bebas Neue'; }
`)
const style = (walkKinds, fields) => ({
  kind: 'style', walkKinds, exprObjectFields: Object.entries(fields).map(([name, expr]) => ({ name, expr })),
})
fs.writeFileSync(path.join(kernDir, 'gea-ir.json'), JSON.stringify({
  components: [{
    exportName: 'App',
    template: {
      html: '<div class=inherits><span>a</span><span>b</span><span>c</span></div>',
      slots: [
        style([{ elem: 0 }], { fontSize: '33', fontFamily: "'Bebas Neue'" }),
        style([{ elem: 1 }], { fontSize: "'27px'", color: "'#fff'" }),
        style([{ elem: 2 }], { fontSize: 'big ? 50 : 12' }),
      ],
    },
  }],
}))
execFileSync(process.execPath, [
  path.join(repoRoot, 'packages/core/scripts/generate-gea-embedded-fonts.mjs'),
  '--app-dir', appDir,
  '--css-dir', kernDir,
  '--out-cpp', kernCpp,
  '--out-h', path.join(tempRoot, 'kern.h'),
], { cwd: appDir, stdio: 'pipe' })
const kerned = fs.readFileSync(kernCpp, 'utf8')
const kernSizes = [...kerned.matchAll(/font_data_\d+\s*=\s*\{\s*(?:\.id = )?\d+,\s*(?:\.sizePx = )?(\d+),/g)].map((match) => Number(match[1]))
assert.ok(kernSizes.includes(33), 'a literal inline fontSize next to a literal family bakes that pair')
assert.ok(kernSizes.includes(27), 'a family-less inline fontSize bakes for the families the app uses')
assert.equal(kernSizes.includes(50) || kernSizes.includes(12), false, 'a computed inline fontSize bakes nothing')
const fontBlock = (size) => {
  const id = kerned.match(new RegExp(`font_data_(\\d+)\\s*=\\s*\\{\\s*\\.id = \\d+,\\s*\\.sizePx = ${size},`))[1]
  const array = (name) => {
    const body = kerned.match(new RegExp(`${name}_${id}\\[\\d+\\] = \\{([\\s\\S]*?)\\n\\};`))?.[1]
    return body ? body.split(',').map((value) => value.trim()).filter(Boolean).map(Number) : null
  }
  return {
    codepoints: [...kerned.match(new RegExp(`font_glyphs_${id}\\[\\d+\\] = \\{([\\s\\S]*?)\\n\\};`))[1].matchAll(/U\+([0-9A-F]+)/g)]
      .map((match) => parseInt(match[1], 16)),
    left: array('font_kern_left'),
    right: array('font_kern_right'),
    values: array('font_kern_values'),
    data: kerned.match(new RegExp(`font_data_${id}\\s*=\\s*\\{([^}]*)\\}`))[1],
  }
}
const big = fontBlock(40)
assert.match(big.data, /\.atlasBits = 4/, 'baked fonts use the packed 4-bit form')
assert.ok(big.values, 'a kerned packed font carries class kerning tables')
const rightClasses = Number(big.data.match(/\.kernRightClasses = (\d+)/)[1])
const shift = Number(big.data.match(/\.kernShift = (\d+)/)[1])
const kern = (a, b) => {
  const l = big.codepoints.indexOf(a.codePointAt(0))
  const r = big.codepoints.indexOf(b.codePointAt(0))
  return big.values[big.left[l] * rightClasses + big.right[r]] * (1 << shift)
}
assert.ok(kern('A', 'V') < 0, 'A-V is kerned tighter at 40px')
assert.equal(big.left.length, big.codepoints.length, 'one left class per glyph')
const plain = fontBlock(30)
assert.equal(plain.values, null, 'digits 0/1 have no kerned pair, so no tables')
assert.doesNotMatch(plain.data, /kern/, 'an unkerned font carries no kerning fields')
console.log('Embedded font generator kerning and inline sizes passed')

// A size-only class bakes for the family of the elements it lands on, not for
// every family the app uses: `.size-30` sits on an element whose family comes
// from its own `.face-a` class, `.size-40` inherits Face B from its parent, and
// `.orphan-50` styles no static element, so it keeps the all-families bake.
const spreadApp = path.join(tempRoot, 'spread-app')
const spreadDir = path.join(tempRoot, 'spread-css')
fs.mkdirSync(path.join(spreadApp, 'fonts'), { recursive: true })
fs.mkdirSync(spreadDir, { recursive: true })
fs.copyFileSync(path.join(appDir, 'fonts/bebas-neue-400.ttf'), path.join(spreadApp, 'fonts/face.ttf'))
fs.writeFileSync(path.join(spreadApp, 'fonts.css'),
  "@font-face { font-family: 'Face A'; src: url('./fonts/face.ttf'); }\n@font-face { font-family: 'Face B'; src: url('./fonts/face.ttf'); }\n")
fs.writeFileSync(path.join(spreadDir, 'styles.css'), `
.face-a { font-family: 'Face A'; font-size: 12px; }
.face-b { font-family: 'Face B'; font-size: 14px; }
.size-30 { font-size: 30px; }
.size-40 { font-size: 40px; }
.orphan-50 { font-size: 50px; }
`)
fs.writeFileSync(path.join(spreadDir, 'gea-ir.json'), JSON.stringify({
  components: [
    { exportName: 'App', template: { html: '<div><span class="face-a size-30">x</span><div class=face-b><!--0--></div></div>', slots: [
      { kind: 'mount', walkKinds: [{ elem: 1 }, { child: 0 }], payload: { tag: 'Child' } },
    ] } },
    { exportName: 'Child', template: { html: '<span class=size-40>y</span>', slots: [] } },
  ],
}))
const spreadCpp = path.join(tempRoot, 'spread.cpp')
execFileSync(process.execPath, [
  path.join(repoRoot, 'packages/core/scripts/generate-gea-embedded-fonts.mjs'),
  '--app-dir', spreadApp, '--css-dir', spreadDir, '--out-cpp', spreadCpp, '--out-h', path.join(tempRoot, 'spread.h'),
], { cwd: spreadApp, stdio: 'pipe' })
const spread = fs.readFileSync(spreadCpp, 'utf8')
const families = Object.fromEntries([...spread.matchAll(/\{ (\d+), "([^"]+)" \},/g)].map((match) => [match[2], Number(match[1])]))
const pairs = new Set([...spread.matchAll(/\{ (\d+), &font_data_(\d+) \},/g)].map((match) => {
  const size = Number(spread.match(new RegExp(`font_data_${match[2]}\\s*=\\s*\\{\\s*\\.id = \\d+,\\s*\\.sizePx = (\\d+),`))[1])
  return `${Number(match[1]) === families['Face A'] ? 'A' : 'B'}${size}`
}))
for (const pair of ['A12', 'B14', 'A30', 'B40', 'A50', 'B50']) assert.ok(pairs.has(pair), `bakes ${pair}`)
for (const pair of ['B30', 'A40']) assert.equal(pairs.has(pair), false, `does not bake ${pair}`)
console.log('Embedded font generator element-resolved sizes passed')


// A package's @font-face: its stylesheet is outside the app's folder, so only
// the module graph names it. The family is baked from the package's own file,
// found beside the package's stylesheet.
{
  const packageRoot = path.join(tempRoot, 'package-font')
  const packageApp = path.join(packageRoot, 'app')
  const packageDir = path.join(packageRoot, 'ui')
  const packageCssOut = path.join(packageRoot, 'css')
  fs.mkdirSync(packageApp, { recursive: true })
  fs.mkdirSync(path.join(packageDir, 'css'), { recursive: true })
  fs.mkdirSync(path.join(packageDir, 'fonts'), { recursive: true })
  fs.mkdirSync(packageCssOut, { recursive: true })
  fs.copyFileSync(path.join(testDir, 'website/fonts/bebas-neue-400.ttf'), path.join(packageDir, 'fonts/shared.ttf'))
  const packageCss = path.join(packageDir, 'css/fonts.css')
  fs.writeFileSync(packageCss, "@font-face {\n  font-family: 'Shared Face';\n  src: url('../fonts/shared.ttf');\n}\n")
  fs.writeFileSync(path.join(packageCssOut, 'styles.css'), ".title { font-family: 'Shared Face'; font-size: 20px; }\n")
  const graphPath = path.join(packageRoot, 'gea-module-graph.json')
  fs.writeFileSync(graphPath, JSON.stringify({
    modules: [{ id: path.join(packageApp, 'index.tsx'), file: path.join(packageApp, 'index.tsx'), imports: [{ specifier: 'ui/fonts.css', resolvedId: packageCss }] }],
  }))
  const generate = () => {
    const cpp = path.join(packageRoot, 'out.cpp')
    execFileSync(process.execPath, [
      path.join(repoRoot, 'packages/core/scripts/generate-gea-embedded-fonts.mjs'),
      '--app-dir', packageApp, '--css-dir', packageCssOut,
      '--out-cpp', cpp, '--out-h', path.join(packageRoot, 'out.h'),
      '--viewport-width', '200', '--viewport-height', '200', '--device-pixel-ratio', '1',
      '--module-graph', graphPath,
    ], { cwd: packageApp, stdio: 'pipe' })
    return fs.readFileSync(cpp, 'utf8')
  }
  assert.match(generate(), /\{ 0, "Shared Face" \}/, 'a package stylesheet named by the module graph declares the face')

  // The package's stylesheet can @import the one with the rule: beside it, or
  // in another package, with the .css left out or not. Two that import each
  // other are each read once.
  const face = fs.readFileSync(packageCss, 'utf8')
  const other = path.join(packageDir, 'node_modules/faces')
  fs.mkdirSync(other, { recursive: true })
  fs.writeFileSync(path.join(other, 'package.json'), '{ "name": "faces", "version": "1.0.0" }')
  fs.writeFileSync(path.join(other, 'faces.css'), face.replace('../fonts/', '../../fonts/'))
  fs.writeFileSync(path.join(packageDir, 'css/faces.css'), "@import 'fonts.css';\n" + face)
  for (const rule of ['@import url(faces.css) screen;', "@import 'faces/faces.css';", "@import './faces';", "@import url('../css/faces?a#b');"]) {
    fs.writeFileSync(packageCss, rule + "\n@import url('https://example.com/web.css');\n@import 'missing/none.css';\n@import './missing';\n")
    assert.match(generate(), /\{ 0, "Shared Face" \}/, rule)
  }

  // A package names its stylesheet by a `style` field or a `style` export
  // condition, beside the JavaScript that Node would resolve to.
  fs.writeFileSync(path.join(other, 'index.js'), '')
  for (const [rule, entry] of [
    ["@import 'faces';", { main: './index.js', style: './faces.css' }],
    ["@import 'faces';", { exports: { '.': { style: './faces.css', default: './index.js' } } }],
    ["@import 'faces/all';", { exports: { './all': { style: './faces.css', default: './index.js' } } }],
    ["@import 'faces/faces.css';", { style: './none.css', exports: { './faces.css': './faces.css' } }],
  ]) {
    fs.writeFileSync(path.join(other, 'package.json'), JSON.stringify({ name: 'faces', version: '1.0.0', ...entry }))
    // An @import the package does not export is passed over.
    fs.writeFileSync(packageCss, rule + "\n@import 'faces/private.css';\n")
    assert.match(generate(), /\{ 0, "Shared Face" \}/, `${rule} ${JSON.stringify(entry)}`)
  }

  // The app's own rule for the family wins: the package's file, no font now,
  // cannot be baked.
  fs.writeFileSync(path.join(packageDir, 'fonts/shared.ttf'), 'not a font')
  fs.copyFileSync(path.join(testDir, 'website/fonts/bebas-neue-400.ttf'), path.join(packageApp, 'own.ttf'))
  fs.writeFileSync(path.join(packageApp, 'fonts.css'), "@font-face { font-family: 'Shared Face'; src: url(own.ttf); }\n")
  assert.match(generate(), /\{ 0, "Shared Face" \}/, "the app's own face wins")
}

// A face with only a .woff2, which nothing here can read, is passed over with a
// warning: it neither stops the build nor hides another rule for the family.
{
  const webRoot = path.join(tempRoot, 'woff2-only')
  const webApp = path.join(webRoot, 'app')
  const webCss = path.join(webRoot, 'css')
  fs.mkdirSync(webApp, { recursive: true })
  fs.mkdirSync(webCss, { recursive: true })
  fs.writeFileSync(path.join(webApp, 'face.woff2'), 'wOF2 not a font')
  fs.copyFileSync(path.join(testDir, 'website/fonts/bebas-neue-400.ttf'), path.join(webApp, 'face.ttf'))
  fs.writeFileSync(path.join(webApp, 'fonts.css'), [
    "@font-face { font-family: 'Web Only'; src: url(face.woff2); }",
    "@font-face { font-family: 'Web Unused'; src: url(face.woff2); }",
    "@font-face { font-family: 'Web First'; src: url(face.woff2); }",
    "@font-face { font-family: 'Web First'; src: url(face.ttf); }",
  ].join('\n'))
  fs.writeFileSync(path.join(webCss, 'styles.css'), ".a { font-family: 'Web Only'; font-size: 20px; }\n.b { font-family: 'Web First'; font-size: 20px; }\n")
  const cpp = path.join(webRoot, 'out.cpp')
  const result = spawnSync(process.execPath, [
    path.join(repoRoot, 'packages/core/scripts/generate-gea-embedded-fonts.mjs'),
    '--app-dir', webApp, '--css-dir', webCss, '--out-cpp', cpp, '--out-h', path.join(webRoot, 'out.h'),
    '--viewport-width', '200', '--viewport-height', '200', '--device-pixel-ratio', '1',
  ], { cwd: webApp, encoding: 'utf8' })
  assert.equal(result.status, 0, result.stderr)
  assert.deepEqual([...fs.readFileSync(cpp, 'utf8').matchAll(/\{ \d+, "([^"]+)" \}/g)].map((match) => match[1]), ['Web First'])
  assert.match(result.stderr, /"Web Only" is not baked: .*face\.woff2/)
  assert.doesNotMatch(result.stderr, /Web Unused|Web First/)
}

// A .woff is baked into atlases, but the runtime path embeds a font file as it
// is, for a rasterizer that reads no .woff: there anything but a .ttf or .otf is
// passed over like a .woff2, also when the face has a bitmap source, which that
// path does not use.
{
  const woffRoot = path.join(tempRoot, 'woff')
  const woffApp = path.join(woffRoot, 'app')
  const woffCss = path.join(woffRoot, 'css')
  fs.mkdirSync(woffApp, { recursive: true })
  fs.mkdirSync(woffCss, { recursive: true })
  const ttf = fs.readFileSync(path.join(testDir, 'website/fonts/bebas-neue-400.ttf'))
  fs.writeFileSync(path.join(woffApp, 'face.ttf'), ttf)
  fs.writeFileSync(path.join(woffApp, 'face.woff'), woffFrom(ttf))
  fs.writeFileSync(path.join(woffApp, 'face.font'), ttf)
  fs.writeFileSync(path.join(woffApp, 'face.ttc'), Buffer.concat([Buffer.from('ttcf'), ttf]))
  fs.writeFileSync(path.join(woffApp, 'bitmap.json'), '{}')
  const only = "@font-face { font-family: 'Woff Only'; src: local('Woff Only'), url(face.woff) format('woff'); }\n"
  const other = "@font-face { font-family: 'Other Format'; src: url(face.font); }\n"
  const first = "@font-face { font-family: 'Woff First'; src: url(face.woff); }\n@font-face { font-family: 'Woff First'; src: url(face.ttf); }\n"
  const bitmap = "@font-face { font-family: 'Woff Bitmap'; src: url(face.woff); --gea-font-source: url(bitmap.json); }\n"
  const generate = (faces, ...options) => {
    fs.writeFileSync(path.join(woffApp, 'fonts.css'), faces)
    fs.writeFileSync(path.join(woffCss, 'styles.css'), [...new Set([...faces.matchAll(/font-family: ('[^']+')/g)].map((match) => match[1]))]
      .map((family, i) => `.f${i} { font-family: ${family}; font-size: 20px; }\n`).join(''))
    const cpp = path.join(woffRoot, 'out.cpp')
    const result = spawnSync(process.execPath, [
      path.join(repoRoot, 'packages/core/scripts/generate-gea-embedded-fonts.mjs'),
      '--app-dir', woffApp, '--css-dir', woffCss, '--out-cpp', cpp, '--out-h', path.join(woffRoot, 'out.h'),
      '--viewport-width', '200', '--viewport-height', '200', '--device-pixel-ratio', '1', ...options,
    ], { cwd: woffApp, encoding: 'utf8' })
    assert.equal(result.status, 0, result.stderr)
    const families = [...fs.readFileSync(cpp, 'utf8').matchAll(/\{ \d+, "([^"]+)" \}/g)].map((match) => match[1])
    return { families: families.sort(), stderr: result.stderr }
  }
  const baked = generate(only + first)
  assert.deepEqual(baked.families, ['Woff First', 'Woff Only'])
  assert.doesNotMatch(baked.stderr, /is not baked/)
  // A collection is passed over, for a later file or a later rule.
  const collections = generate([
    "@font-face { font-family: 'Collection'; src: url(face.ttc); }",
    "@font-face { font-family: 'Collection List'; src: url(face.ttc), url(face.woff); }",
    "@font-face { font-family: 'Collection First'; src: url(face.ttc); }\n@font-face { font-family: 'Collection First'; src: url(face.font); }",
  ].join('\n'))
  assert.deepEqual(collections.families, ['Collection First', 'Collection List'])
  assert.match(collections.stderr, /"Collection" is not baked: .*face\.ttc /)
  const runtime = generate(only + first + bitmap + other, '--runtime-ttf-fonts')
  assert.deepEqual(runtime.families, ['Woff First'])
  assert.match(runtime.stderr, /"Woff Only" is not baked: .*face\.woff /)
  assert.match(runtime.stderr, /"Other Format" is not baked: .*face\.font /)
  assert.match(runtime.stderr, /"Woff Bitmap" is not baked: .*face\.woff /)
  assert.doesNotMatch(runtime.stderr, /"Woff First"/)
}

// Which of a family's rules gives the font. The two files differ in their glyphs,
// so what is baked tells them apart: `latin.ttf` has an A, `other.ttf` has none.
{
  const ttf = fs.readFileSync(path.join(testDir, 'website/fonts/bebas-neue-400.ttf'))
  const choose = (name, { files, graph = [], options = [] }) => {
    const root = path.join(tempRoot, 'choose', name)
    const write = (file, content) => {
      fs.mkdirSync(path.dirname(path.join(root, file)), { recursive: true })
      fs.writeFileSync(path.join(root, file), content)
    }
    fs.mkdirSync(path.join(root, 'app'), { recursive: true })
    for (const [file, css] of Object.entries(files)) {
      write(file, css)
      for (const [font, content] of [['latin.ttf', ttf], ['other.ttf', withoutLatin(ttf)], ['latin.woff2', 'wOF2 not a font'], ['other.woff2', 'wOF2 not a font'], ['broken.ttf', 'not a font']])
        write(path.join(path.dirname(file), font), content)
    }
    write('css/styles.css', ".a { font-family: 'Split'; font-size: 20px; }\n")
    write('graph.json', JSON.stringify({ modules: [{ id: path.join(root, 'app/index.js'), imports: graph.map((file) => ({ resolvedId: path.join(root, file) })) }] }))
    const result = spawnSync(process.execPath, [
      path.join(repoRoot, 'packages/core/scripts/generate-gea-embedded-fonts.mjs'),
      '--app-dir', path.join(root, 'app'), '--css-dir', path.join(root, 'css'), '--out-cpp', path.join(root, 'out.cpp'), '--out-h', path.join(root, 'out.h'),
      '--viewport-width', '200', '--viewport-height', '200', '--device-pixel-ratio', '1', '--module-graph', path.join(root, 'graph.json'), ...options,
    ], { cwd: path.join(root, 'app'), encoding: 'utf8' })
    const cpp = result.status === 0 ? fs.readFileSync(path.join(root, 'out.cpp'), 'utf8') : ''
    return { ...result, cpp, family: /\{ 0, "Split" \}/.test(cpp) }
  }
  const rule = (src, more = '') => `@font-face { font-family: 'Split'; src: ${src}; ${more} }\n`
  const only = (font, options) => choose(`only-${font}${options?.length ? '-runtime' : ''}`, { files: { 'app/fonts.css': rule(`url(${font}.ttf)`) }, options }).cpp
  const latin = only('latin')
  assert.notEqual(latin, only('other'), 'the two files bake different glyphs')
  const glyphs = (cpp) => cpp.match(/\{ 0x[0-9a-f]+u, [^}]*\}/g).slice(0, 95).join()
  const bakesLatin = (name, input) => {
    const { cpp, stderr, status } = choose(name, input)
    assert.equal(status, 0, stderr)
    assert.equal(glyphs(cpp), glyphs(latin), name)
    assert.doesNotMatch(stderr, /not baked/, name)
  }

  // Split by unicode-range, as font packages ship: Latin is the last file.
  const subsets = (format) => rule(`url(other.woff2), url(other.${format})`, 'unicode-range: U+0460-052F;')
    + rule(`url(latin.woff2), url(latin.${format})`, 'unicode-range: U+0000-00FF, U+0131;')
  bakesLatin('package-subsets', { files: { 'ui/fonts.css': subsets('ttf') }, graph: ['ui/fonts.css'] })
  bakesLatin('app-subsets', { files: { 'app/fonts.css': subsets('ttf') } })
  const runtime = choose('runtime-subsets', { files: { 'app/fonts.css': subsets('ttf') }, options: ['--runtime-ttf-fonts'] })
  const bytes = (cpp) => cpp.match(/gea_runtime_ttf_0_deflated\[\d+\] = \{[^}]*\}/)[0]
  assert.ok(bytes(runtime.cpp) === bytes(only('latin', ['--runtime-ttf-fonts'])), 'the runtime font is the Latin file')
  // When the Latin file cannot be read, another subset is no replacement.
  const unreadable = choose('unreadable-latin', { files: { 'app/fonts.css': rule('url(other.ttf)', 'unicode-range: U+0460-052F;') + rule('url(latin.woff2)', 'unicode-range: U+0-FF;') } })
  assert.equal(unreadable.family, false)
  assert.match(unreadable.stderr, /"Split" is not baked/)
  // Latin comes before the regular weight.
  bakesLatin('latin-other-weight', { files: { 'app/fonts.css': rule('url(other.ttf)', 'unicode-range: U+0460-052F;') + rule('url(latin.ttf)', 'font-weight: 500; unicode-range: U+0-FF;') } })
  // One face whose range only adds to the baseline is still the family's.
  const extra = choose('extra-range', { files: { 'app/fonts.css': rule('url(latin.ttf)', 'unicode-range: U+00A1-017F;') } })
  assert.ok(extra.family, extra.stderr)
  // Nor does such a range put it behind a bolder face, or one that cannot be
  // read, that has no range.
  bakesLatin('extra-range-regular', { files: { 'app/fonts.css': rule('url(latin.ttf)', 'unicode-range: U+00A1-017F;') + rule('url(other.ttf)', 'font-weight: 700;') } })
  bakesLatin('extra-range-readable', { files: { 'app/fonts.css': rule('url(latin.ttf)', 'unicode-range: U+00A1-017F;') + rule('url(latin.woff2)') } })

  // The regular weight and style, wherever they are.
  for (const [i, descriptor] of ['font-weight: 700;', 'font-weight: bold;', 'font-weight: 300;', 'font-weight: 600 800;', 'font-style: italic;'].entries())
    bakesLatin(`weight-${i}`, { files: { 'app/fonts.css': rule("local('Split'), url(other.ttf)", descriptor) + rule('url(latin.ttf)', 'font-weight: 400;') } })
  bakesLatin('variable-weight', { files: { 'app/fonts.css': rule('url(other.ttf)', 'font-weight: 500;') + rule('url(latin.ttf)', 'font-weight: 100 900;') } })

  // The app's own rule comes before one of a package, installed in the app's
  // folder or imported, even when the package's is the more regular.
  for (const [i, src] of ['url(other.ttf)', "local('Split'), url(other.ttf)"].entries()) {
    const files = { 'app/node_modules/kit/fonts.css': rule(src), 'app/src/fonts.css': rule('url(latin.ttf)', 'font-weight: 700;') }
    bakesLatin(`installed-${i}`, { files })
    bakesLatin(`installed-imported-${i}`, { files, graph: ['app/node_modules/kit/fonts.css'] })
  }
  // With no rule of the app's own, the installed package's is used.
  bakesLatin('installed-only', { files: { 'app/node_modules/kit/fonts.css': rule('url(latin.ttf)') } })

  // The file of --default-font-face gives way to the app's own rule alone.
  const byDefault = (name, files) => bytes(choose(`default-${name}`, {
    files, graph: ['ui/fonts.css'],
    options: ['--runtime-ttf-fonts', '--default-font-face', `Split=${path.join(testDir, 'website/fonts/bebas-neue-400.ttf')}`],
  }).cpp)
  const given = byDefault('alone', {})
  assert.ok(byDefault('package', { 'ui/fonts.css': rule('url(other.ttf)') }) === given, "a package's rule leaves the default font")
  assert.ok(byDefault('installed', { 'app/node_modules/kit/fonts.css': rule('url(other.ttf)') }) === given, "an installed package's rule leaves the default font")
  assert.ok(byDefault('app', { 'app/fonts.css': rule('url(other.ttf)') }) !== given, "the app's own rule replaces the default font")

  // A package's bad descriptor costs that descriptor, and is told if the family
  // is used. In the app's own rule it stops the build.
  for (const [i, [bad, message]] of [['unicode-range: U+0-FF,;', /invalid unicode-range/], ['--gea-font-source: url(none.json);', /missing bitmap font source/]].entries()) {
    const used = choose(`bad-used-${i}`, { files: { 'ui/fonts.css': rule('url(latin.ttf)', bad) }, graph: ['ui/fonts.css'] })
    assert.equal(used.status, 0, used.stderr)
    assert.equal(glyphs(used.cpp), glyphs(latin))
    assert.match(used.stderr, message)
    const unused = choose(`bad-unused-${i}`, { files: { 'ui/fonts.css': rule('url(latin.ttf)', bad).replace('Split', 'Unused') }, graph: ['ui/fonts.css'] })
    assert.equal(unused.status, 0, unused.stderr)
    assert.doesNotMatch(unused.stderr, message)
    const own = choose(`bad-own-${i}`, { files: { 'app/fonts.css': rule('url(latin.ttf)', bad) } })
    assert.equal(own.status, 1)
    assert.match(own.stderr, message)
  }

  // Nor does a package's font that cannot be parsed stop the build: another of
  // its rules gives the font, or none does.
  const broken = (name, css) => choose(`broken-${name}`, { files: { 'ui/fonts.css': css }, graph: ['ui/fonts.css'] })
  const unparsed = broken('used', rule('url(other.woff2), url(broken.ttf)'))
  assert.equal(unparsed.status, 0, unparsed.stderr)
  assert.equal(unparsed.family, false)
  assert.match(unparsed.stderr, /"Split" is not baked: .*broken\.ttf/)
  bakesLatin('broken-regular', { files: { 'ui/fonts.css': rule('url(broken.ttf)') + rule('url(latin.ttf)', 'font-weight: 700;') }, graph: ['ui/fonts.css'] })
  const unusedBroken = broken('unused', rule('url(broken.ttf)').replace('Split', 'Unused'))
  assert.equal(unusedBroken.status, 0, unusedBroken.stderr)
  assert.doesNotMatch(unusedBroken.stderr, /not baked/)
  assert.equal(choose('broken-own', { files: { 'app/fonts.css': rule('url(broken.ttf)') } }).status, 1)

  // An @import with no space before the quote, as minifiers write it.
  for (const [i, quote] of ['"', "'"].entries())
    bakesLatin(`import-${i}`, { files: { 'ui/index.css': `@import${quote}./fonts.css${quote};`, 'ui/fonts.css': rule('url(latin.ttf)') }, graph: ['ui/index.css'] })
}

// The same font with a character map that has one Cyrillic letter alone.
function withoutLatin(ttf) {
  const cmap = Buffer.from([
    0, 0, 0, 1, 0, 3, 0, 1, 0, 0, 0, 12, // version, one table: Windows, Unicode BMP, at 12
    0, 4, 0, 32, 0, 0, 0, 4, 0, 4, 0, 1, 0, 0, // format 4, two segments
    0x04, 0x60, 0xff, 0xff, 0, 0, 0x04, 0x60, 0xff, 0xff, // ends, padding, starts
    0xfb, 0xa4, 0, 1, 0, 0, 0, 0, // deltas: U+0460 is glyph 4; range offsets
  ])
  const count = ttf.readUInt16BE(4)
  const header = Buffer.from(ttf.subarray(0, 12 + 16 * count))
  const chunks = [header]
  let offset = header.length
  for (let i = 0; i < count; i++) {
    const record = 12 + 16 * i
    const start = ttf.readUInt32BE(record + 8)
    const isCmap = ttf.toString('latin1', record, record + 4) === 'cmap'
    const table = isCmap ? cmap : ttf.subarray(start, start + ttf.readUInt32BE(record + 12))
    header.writeUInt32BE(offset, record + 8)
    header.writeUInt32BE(table.length, record + 12)
    const padded = Buffer.concat([table, Buffer.alloc(-table.length & 3)])
    chunks.push(padded)
    offset += padded.length
  }
  return Buffer.concat(chunks)
}

// The same font as a .woff: its tables, each compressed.
function woffFrom(ttf) {
  const count = ttf.readUInt16BE(4)
  const header = Buffer.alloc(44 + 20 * count)
  const chunks = [header]
  let offset = header.length
  for (let i = 0; i < count; i++) {
    const record = 12 + 16 * i
    const start = ttf.readUInt32BE(record + 8)
    const length = ttf.readUInt32BE(record + 12)
    const table = ttf.subarray(start, start + length)
    const deflated = zlib.deflateSync(table)
    const data = deflated.length < length ? deflated : table
    const entry = 44 + 20 * i
    ttf.copy(header, entry, record, record + 4)
    header.writeUInt32BE(offset, entry + 4)
    header.writeUInt32BE(data.length, entry + 8)
    header.writeUInt32BE(length, entry + 12)
    ttf.copy(header, entry + 16, record + 4, record + 8)
    const padded = Buffer.concat([data, Buffer.alloc(-data.length & 3)])
    chunks.push(padded)
    offset += padded.length
  }
  header.write('wOFF', 0, 'latin1')
  ttf.copy(header, 4, 0, 4)
  header.writeUInt32BE(offset, 8)
  header.writeUInt16BE(count, 12)
  header.writeUInt32BE(ttf.length, 16)
  return Buffer.concat(chunks)
}

// The file of a face: a .ttf after a .woff2 or local() in the src list, one
// whose url is percent-encoded, and the last of several src declarations.
{
  const srcRoot = path.join(tempRoot, 'src-lists')
  const srcApp = path.join(srcRoot, 'app')
  const srcCss = path.join(srcRoot, 'css')
  fs.mkdirSync(path.join(srcApp, 'fonts'), { recursive: true })
  fs.mkdirSync(srcCss, { recursive: true })
  for (const name of ['plain.ttf', 'My Font.ttf', '100%.ttf'])
    fs.copyFileSync(path.join(testDir, 'website/fonts/bebas-neue-400.ttf'), path.join(srcApp, 'fonts', name))
  // Baking either of these would stop the build.
  fs.writeFileSync(path.join(srcApp, 'fonts/face.woff2'), 'wOF2 not a font')
  fs.writeFileSync(path.join(srcApp, 'fonts/old.ttf'), 'not a font')
  const sources = {
    'After Woff2': "src: local('Bebas'), url('fonts/face.woff2') format('woff2'), url('fonts/plain.ttf') format('truetype');",
    'After Inline': 'src: url(data:font/woff2;base64,AAAA) format("woff2"), url(fonts/plain.ttf);',
    'After Quoted Inline': `src: url( "data:image/svg+xml;utf8,<g transform='scale(2);'/>" ) format('svg'), url('fonts/plain.ttf');`,
    'After Single Quoted': "src: url('data:font/woff2;name=a(1);base64,AAAA') format('woff2'), url(fonts/plain.ttf);",
    Encoded: "src: url('fonts/My%20Font.ttf');",
    Percent: "src: url('fonts/100%.ttf');",
    'Last Src': "src: url('fonts/old.ttf'); src: url('fonts/none.eot?#iefix'), url('fonts/plain.ttf');",
  }
  const families = Object.keys(sources)
  fs.writeFileSync(path.join(srcApp, 'fonts.css'), families.map((family) => `@font-face { font-family: '${family}'; ${sources[family]} }\n`).join(''))
  fs.writeFileSync(path.join(srcCss, 'styles.css'), families.map((family, i) => `.f${i} { font-family: '${family}'; font-size: 20px; }\n`).join(''))
  const cpp = path.join(srcRoot, 'out.cpp')
  execFileSync(process.execPath, [
    path.join(repoRoot, 'packages/core/scripts/generate-gea-embedded-fonts.mjs'),
    '--app-dir', srcApp, '--css-dir', srcCss, '--out-cpp', cpp, '--out-h', path.join(srcRoot, 'out.h'),
    '--viewport-width', '200', '--viewport-height', '200', '--device-pixel-ratio', '1',
  ], { cwd: srcApp, stdio: 'pipe' })
  const baked = [...fs.readFileSync(cpp, 'utf8').matchAll(/\{ \d+, "([^"]+)" \}/g)].map((match) => match[1])
  assert.deepEqual(baked.sort(), families.filter((family) => family !== 'Missing').sort())
}
console.log('Embedded font generator src lists passed')
