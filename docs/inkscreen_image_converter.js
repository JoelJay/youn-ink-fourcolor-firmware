#!/usr/bin/env node
/**
 * InkScreen image converter for NAS / local push services.
 *
 * What the device /upload API expects:
 * - 400x300 1bpp black/white raw buffer: 15000 bytes
 * - 400x300 2bpp black/white/yellow/red raw buffer: 30000 bytes
 *
 * The algorithm matches the firmware HTML uploader:
 * 1. Decode the source image to RGBA.
 * 2. Optionally rotate and resize/crop (`--fit cover` or `--fit contain`) to 400x300 on a white background.
 * 3. Apply Floyd-Steinberg dithering.
 * 4. Pack pixels into the raw format expected by /upload.
 *
 * This file has no dependency for the core conversion functions. The optional
 * CLI uses `sharp` only for image decode/resize:
 *
 *   npm install sharp
 *   node inkscreen_image_converter.js input.jpg output.bin bwry2bpp --fit cover
 *   curl -X POST "http://DEVICE_IP/upload?format=bwry2bpp" \
 *     -H "Content-Type: application/octet-stream" \
 *     --data-binary "@output.bin"
 */

const SCREEN_WIDTH = 400;
const SCREEN_HEIGHT = 300;
const PIXELS = SCREEN_WIDTH * SCREEN_HEIGHT;
const SIZE_1BPP = PIXELS / 8;
const SIZE_2BPP = PIXELS * 2 / 8;

/**
 * Convert a 400x300 RGBA buffer to 1bpp black/white raw data.
 *
 * Output packing:
 * - 8 pixels per byte.
 * - pixel 0 uses bit 7, pixel 7 uses bit 0.
 * - bit 1 = white, bit 0 = black.
 */
function rgbaTo1bpp(rgba, width = SCREEN_WIDTH, height = SCREEN_HEIGHT) {
  assertRgba(rgba, width, height);

  const gray = new Int16Array(width * height);
  for (let p = 0, i = 0; p < gray.length; p += 1, i += 4) {
    // Same integer luminance approximation as the HTML uploader.
    gray[p] = ((rgba[i] * 30 + rgba[i + 1] * 59 + rgba[i + 2] * 11) / 100) | 0;
  }

  const out = new Uint8Array(width * height / 8);

  for (let y = 0; y < height; y += 1) {
    for (let x = 0; x < width; x += 1) {
      const p = y * width + x;
      const old = clamp(gray[p], 0, 255);
      const next = old > 128 ? 255 : 0;
      const err = old - next;

      if (next > 128) {
        out[p >> 3] |= 1 << (7 - (p & 7));
      }

      diffuseGray(gray, width, height, x, y, err);
    }
  }

  return out;
}

/**
 * Convert a 400x300 RGBA buffer to 2bpp black/white/yellow/red raw data.
 *
 * Palette selection uses weighted RGB distance:
 * - black:  [0, 0, 0]
 * - white:  [255, 255, 255]
 * - red:    [255, 0, 0]
 * - yellow: [255, 255, 0]
 *
 * Output packing:
 * - 4 pixels per byte.
 * - pixel 0 uses bits 7..6, pixel 3 uses bits 1..0.
 * - device color codes: black=0, white=1, yellow=2, red=3.
 */
function rgbaToBwry2bpp(rgba, width = SCREEN_WIDTH, height = SCREEN_HEIGHT) {
  assertRgba(rgba, width, height);

  const work = new Array(height);
  for (let y = 0; y < height; y += 1) {
    work[y] = new Array(width);
    for (let x = 0; x < width; x += 1) {
      const i = (y * width + x) * 4;
      work[y][x] = { r: rgba[i], g: rgba[i + 1], b: rgba[i + 2] };
    }
  }

  const palette = [
    [0, 0, 0],
    [255, 255, 255],
    [255, 0, 0],
    [255, 255, 0],
  ];

  const out = new Uint8Array(width * height * 2 / 8);

  for (let y = 0; y < height; y += 1) {
    for (let x = 0; x < width; x += 1) {
      const old = work[y][x];
      let minDistance = Number.POSITIVE_INFINITY;
      let paletteIndex = 0;
      let selected = palette[0];

      for (let k = 0; k < palette.length; k += 1) {
        const candidate = palette[k];
        const distance =
          0.299 * (old.r - candidate[0]) ** 2 +
          0.587 * (old.g - candidate[1]) ** 2 +
          0.114 * (old.b - candidate[2]) ** 2;
        if (distance < minDistance) {
          minDistance = distance;
          paletteIndex = k;
          selected = candidate;
        }
      }

      // Palette index order above is black, white, red, yellow. The device
      // raw format uses black=0, white=1, yellow=2, red=3.
      const deviceColor = paletteIndex === 0 ? 0 :
        paletteIndex === 1 ? 1 :
        paletteIndex === 2 ? 3 : 2;

      const p = y * width + x;
      out[p >> 2] |= deviceColor << (6 - ((p & 3) * 2));

      const errR = old.r - selected[0];
      const errG = old.g - selected[1];
      const errB = old.b - selected[2];
      diffuseRgb(work, width, height, x, y, errR, errG, errB);
    }
  }

  return out;
}

function assertRgba(rgba, width, height) {
  if (!rgba || typeof rgba.length !== "number") {
    throw new Error("rgba must be a Uint8Array/Buffer-like object");
  }
  if (rgba.length !== width * height * 4) {
    throw new Error(`rgba length must be ${width * height * 4}, got ${rgba.length}`);
  }
}

function clamp(value, min, max) {
  return Math.max(min, Math.min(max, value));
}

function diffuseGray(gray, width, height, x, y, err) {
  const p = y * width + x;
  if (x + 1 < width) gray[p + 1] += err * 7 / 16;
  if (y + 1 < height) {
    if (x > 0) gray[p + width - 1] += err * 3 / 16;
    gray[p + width] += err * 5 / 16;
    if (x + 1 < width) gray[p + width + 1] += err / 16;
  }
}

function diffuseRgb(work, width, height, x, y, errR, errG, errB) {
  const add = (dy, dx, factor) => {
    const ny = y + dy;
    const nx = x + dx;
    if (ny < 0 || ny >= height || nx < 0 || nx >= width) return;
    work[ny][nx].r += errR * factor;
    work[ny][nx].g += errG * factor;
    work[ny][nx].b += errB * factor;
  };

  add(0, 1, 7 / 16);
  add(1, -1, 3 / 16);
  add(1, 0, 5 / 16);
  add(1, 1, 1 / 16);
}

async function loadImageRgbaWithSharp(inputPath, options = {}) {
  let sharp;
  try {
    sharp = require("sharp");
  } catch (err) {
    throw new Error("CLI mode requires sharp. Run: npm install sharp");
  }

  const fit = options.fit || "contain";
  if (fit !== "cover" && fit !== "contain") {
    throw new Error(`Unsupported fit mode "${fit}". Expected "cover" or "contain".`);
  }

  const rotate = options.rotate === undefined ? 0 : Number(options.rotate);
  if (!Number.isFinite(rotate)) {
    throw new Error(`Invalid rotate degrees "${options.rotate}". Expected a finite number.`);
  }

  let pipeline = sharp(inputPath);
  if (rotate !== 0) {
    pipeline = pipeline.rotate(rotate, {
      background: { r: 255, g: 255, b: 255, alpha: 1 },
    });
  }

  const resizeOptions = {
    fit,
    background: { r: 255, g: 255, b: 255, alpha: 1 },
  };
  if (fit === "cover") {
    resizeOptions.position = "centre";
  }

  const { data } = await pipeline
    .resize(SCREEN_WIDTH, SCREEN_HEIGHT, resizeOptions)
    .ensureAlpha()
    .raw()
    .toBuffer({ resolveWithObject: true });

  return data;
}

function parseCliArgs(argv) {
  const positional = [];
  let fit = "contain";
  let rotate = 0;

  for (let i = 0; i < argv.length; i += 1) {
    const arg = argv[i];
    if (arg === "--fit") {
      if (i + 1 >= argv.length) {
        throw new Error("Missing value for --fit (expected cover or contain)");
      }
      fit = argv[++i];
    } else if (arg.startsWith("--fit=")) {
      fit = arg.slice("--fit=".length);
    } else if (arg === "--rotate") {
      if (i + 1 >= argv.length) {
        throw new Error("Missing value for --rotate (expected degrees)");
      }
      rotate = Number(argv[++i]);
    } else if (arg.startsWith("--rotate=")) {
      rotate = Number(arg.slice("--rotate=".length));
    } else if (arg.startsWith("--")) {
      throw new Error(`Unknown option: ${arg}`);
    } else {
      positional.push(arg);
    }
  }

  const [input, output, format = "bwry2bpp"] = positional;
  if (fit !== "cover" && fit !== "contain") {
    throw new Error(`Invalid --fit value "${fit}". Expected "cover" or "contain".`);
  }
  if (!Number.isFinite(rotate)) {
    throw new Error("Invalid --rotate value. Expected a finite number of degrees.");
  }
  if (format !== "bwry2bpp" && format !== "1bpp") {
    throw new Error(`Invalid format "${format}". Expected "bwry2bpp" or "1bpp".`);
  }

  return { input, output, format, fit, rotate };
}

async function cli() {
  const fs = require("fs/promises");
  const { input, output, format, fit, rotate } = parseCliArgs(process.argv.slice(2));

  if (!input || !output) {
    console.error(
      "Usage: node inkscreen_image_converter.js <input-image> <output.bin> [bwry2bpp|1bpp] [--fit cover|contain] [--rotate <degrees>]"
    );
    process.exit(2);
  }

  const rgba = await loadImageRgbaWithSharp(input, { fit, rotate });
  const bin = format === "1bpp" ? rgbaTo1bpp(rgba) : rgbaToBwry2bpp(rgba);
  await fs.writeFile(output, bin);

  const expected = format === "1bpp" ? SIZE_1BPP : SIZE_2BPP;
  console.log(
    `Wrote ${output} (${bin.length} bytes, expected ${expected}, format=${format}, fit=${fit}, rotate=${rotate})`
  );
}

if (typeof module !== "undefined") {
  module.exports = {
    SCREEN_WIDTH,
    SCREEN_HEIGHT,
    SIZE_1BPP,
    SIZE_2BPP,
    rgbaTo1bpp,
    rgbaToBwry2bpp,
    loadImageRgbaWithSharp,
    parseCliArgs,
  };
}

if (require.main === module) {
  cli().catch((err) => {
    console.error(err.message || err);
    process.exit(1);
  });
}
