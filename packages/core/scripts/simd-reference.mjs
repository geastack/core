// The `Simd` lane kernels in plain JavaScript, straight from their definitions
// in index.d.ts. Native code has to agree with this to the last bit, and an
// app's own scripts can use it to run code that calls `Simd` under Node.
const fits = (start, count, array) => start >= 0 && count >= 0 && start + count <= array.length
const average = (p, q, halves, up) => (p & q) + (((p ^ q) & halves) >> 1) + (up ? (p ^ q) & ~halves & 0xffff : 0)

function enlarge(out, outStart, from, above, below, count, halves) {
  if (count <= 0 || !fits(outStart, count * 2, out) || !fits(above, count + 1, from) || !fits(below, count + 1, from)) return
  // Every second value rounds up, so that dithered pictures get no lines.
  const up = above === below ? 0 : 1
  let here = average(from[above], from[below], halves, up === 0)

  for (let i = 0; i < count; i++) {
    const next = average(from[above + i + 1], from[below + i + 1], halves, ((i + 1) & 1) === up)

    out[outStart + i * 2] = here
    out[outStart + i * 2 + 1] = average(here, next, halves, (i & 1) === up)
    here = next
  }
}

export const Simd = {
  lanes: (length) => new Int16Array(length),

  interleave(out, outStart, outRow, lanes, start, row, step, skip, planes, groups, rows) {
    if (planes <= 0 || planes > 16 || groups <= 0 || rows <= 0) return
    if (Math.min(outStart, outRow, start, row, step, skip) < 0) return
    if (outStart + (rows - 1) * outRow + groups * 8 * planes > out.length) return
    if (start + (rows - 1) * row + (groups - 1) * step + (planes - 1) * skip + 8 > lanes.length) return
    for (let r = 0; r < rows; r++) {
      for (let g = 0; g < groups; g++) {
        for (let i = 0; i < 8; i++) {
          for (let p = 0; p < planes; p++) {
            out[outStart + r * outRow + (g * 8 + i) * planes + p] = lanes[start + r * row + g * step + p * skip + i]
          }
        }
      }
    }
  },

  enlarge565(out, outStart, from, above, below, count) {
    enlarge(out, outStart, from, above, below, count, 0xf7de)
  },

  enlarge(out, outStart, from, above, below, count) {
    enlarge(out, outStart, from, above, below, count, 0xfffe)
  },

  blend565(out, outStart, over, overStart, opacity, opacityStart, count) {
    if (!fits(outStart, count, out) || !fits(overStart, count, over) || !fits(opacityStart, count, opacity)) return
    for (let i = 0; i < count; i++) {
      const p = out[outStart + i]
      const q = over[overStart + i]
      const mix = (below, above) => below + (((above - below) * opacity[opacityStart + i]) >> 5)

      out[outStart + i] = (mix(p >> 11, q >> 11) << 11) | (mix((p >> 5) & 63, (q >> 5) & 63) << 5) | mix(p & 31, q & 31)
    }
  },
}
