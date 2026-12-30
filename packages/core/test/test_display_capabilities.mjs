import { execFileSync } from 'node:child_process'
import { mkdirSync } from 'node:fs'
import { test } from 'node:test'
import { fileURLToPath } from 'node:url'

const cwd = fileURLToPath(new URL('../../', import.meta.url))
const output = fileURLToPath(new URL('./.build/display-capabilities', import.meta.url))
mkdirSync(new URL('./.build/', import.meta.url), { recursive: true })

// Compile the actual display facade with the same definitions used by panel targets.
for (const [name, defines, radius, colors, refresh] of [
  ['rectangular', [], 0, [], 0],
  ['rounded', ['CORNER_RADIUS=114'], 114, [], 0],
  ['round color e-paper', ['ROUND=1', 'REFRESH_MS=18000', 'PALETTE=0x000000,0xffffff,0xffff00,0xff0000,0x0000ff,0x00ff00'],
    200, ['#000000', '#ffffff', '#ffff00', '#ff0000', '#0000ff', '#00ff00'], 18000],
  ['black and white', ['MONOCHROME=1'], 0, ['#000000', '#ffffff'], 0],
  ['gray4', ['MONOCHROME=1'], 0, Array.from('0123456789abcdef', digit => '#' + digit.repeat(6)), 0],
]) {
  test(name, () => {
    const flags = defines.map(value => '-DGEA_EMBEDDED_DISPLAY_' + value)
    if (name === 'gray4') flags.push('-DGEA_EMBEDDED_PIXEL_FORMAT=3')
    execFileSync(process.env.CXX || 'clang++', [
      '-std=c++20', '-Icore/include', '-Ihost/include', '-Iengine', '-Iengine/ui', '-Ielements/ui',
      '-Ielements', '-Iengine/vendor/AnimatedGIF', '-DGEA_EMBEDDED_DIRECT_CANVAS_CONTEXT=1',
      '-DGEA_EMBEDDED_DISPLAY_WIDTH=400', '-DGEA_EMBEDDED_DISPLAY_HEIGHT=400', ...flags, '-x', 'c++', '-', '-o', output,
    ], { cwd, input: `
      #include "host/display.h"
      #include <cassert>
      int main() {
        const auto& display = gea::host::Display;
        assert(display.cornerRadius() == ${radius});
        assert(display.refreshTime() == ${refresh});
        const std::vector<std::string> palette = {${colors.map(c => JSON.stringify(c)).join(',')}};
        assert(display.palette() == palette);
      }
    ` })
    execFileSync(output)
  })
}
