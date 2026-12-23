#!/usr/bin/env node
"use strict";

const assert = require("assert");
const { spawnSync } = require("child_process");
const fs = require("fs");
const Module = require("module");
const os = require("os");
const path = require("path");

const converterPath = path.join(__dirname, "inkscreen_image_converter.js");
const converter = require(converterPath);

function testCliRejectsInvalidFormats() {
  for (const badFormat of ["4bpp", "rgb", "jpeg", ""]) {
    const res = spawnSync(
      process.execPath,
      [converterPath, "input.jpg", "/tmp/unused_out.bin", badFormat],
      { encoding: "utf8" }
    );
    assert.strictEqual(
      res.status,
      2,
      `Expected exit code 2 for format "${badFormat}", got ${res.status} (stderr: ${res.stderr})`
    );
    assert.match(
      res.stderr,
      /Unsupported format/i,
      `Expected clear error message for format "${badFormat}", got: ${res.stderr}`
    );
  }

  const missingArgs = spawnSync(process.execPath, [converterPath, "only_input.jpg"], {
    encoding: "utf8",
  });
  assert.strictEqual(missingArgs.status, 2, "Expected exit code 2 when output argument is missing");
  assert.match(missingArgs.stderr, /Usage:/);
}

async function testSharpCallsRotateBeforeResize() {
  const calls = [];
  const fakeRgba = Buffer.alloc(converter.SCREEN_WIDTH * converter.SCREEN_HEIGHT * 4, 255);

  const fakeSharp = (inputPath) => {
    calls.push(["sharp", inputPath]);
    const pipeline = {
      rotate(...args) {
        calls.push(["rotate", ...args]);
        return pipeline;
      },
      resize(width, height, opts) {
        calls.push(["resize", width, height, opts]);
        return pipeline;
      },
      ensureAlpha() {
        calls.push(["ensureAlpha"]);
        return pipeline;
      },
      raw() {
        calls.push(["raw"]);
        return pipeline;
      },
      async toBuffer(opts) {
        calls.push(["toBuffer", opts]);
        return { data: fakeRgba };
      },
    };
    return pipeline;
  };

  const originalLoad = Module._load;
  Module._load = function patchedLoad(request, parent, isMain) {
    if (request === "sharp") {
      return fakeSharp;
    }
    return originalLoad.call(this, request, parent, isMain);
  };

  try {
    const data = await converter.loadImageRgbaWithSharp("portrait_exif_6.jpg");
    assert.strictEqual(data.length, converter.SCREEN_WIDTH * converter.SCREEN_HEIGHT * 4);
  } finally {
    Module._load = originalLoad;
  }

  const methodOrder = calls.map((entry) => entry[0]);
  const rotateIdx = methodOrder.indexOf("rotate");
  const resizeIdx = methodOrder.indexOf("resize");
  assert.ok(rotateIdx !== -1, `Expected .rotate() to be called, got: ${methodOrder.join(" -> ")}`);
  assert.ok(resizeIdx !== -1, `Expected .resize() to be called, got: ${methodOrder.join(" -> ")}`);
  assert.ok(
    rotateIdx < resizeIdx,
    `Expected .rotate() before .resize(), got: ${methodOrder.join(" -> ")}`
  );
  assert.deepStrictEqual(calls[rotateIdx], ["rotate"]);
  assert.deepStrictEqual(calls[resizeIdx], [
    "resize",
    converter.SCREEN_WIDTH,
    converter.SCREEN_HEIGHT,
    {
      fit: "contain",
      background: { r: 255, g: 255, b: 255, alpha: 1 },
    },
  ]);
}

async function testExifPortraitOrientationWithRealSharpIfInstalled() {
  let sharp;
  try {
    sharp = require("sharp");
  } catch (_) {
    console.log("Skipping live sharp EXIF JPEG test (sharp not installed)");
    return;
  }

  // Create a raw 300x100 landscape image where the left half is pure black and
  // the right half is pure red, then tag it with EXIF Orientation=6 (90 deg CW).
  // After EXIF auto-rotation it becomes a 100x300 portrait image:
  // top half = black, bottom half = red, with white letterbox padding on left/right
  // inside the 400x300 canvas.
  const rawWidth = 300;
  const rawHeight = 100;
  const raw = Buffer.alloc(rawWidth * rawHeight * 3);
  for (let y = 0; y < rawHeight; y += 1) {
    for (let x = 0; x < rawWidth; x += 1) {
      const idx = (y * rawWidth + x) * 3;
      if (x < rawWidth / 2) {
        raw[idx] = 0;
        raw[idx + 1] = 0;
        raw[idx + 2] = 0;
      } else {
        raw[idx] = 255;
        raw[idx + 1] = 0;
        raw[idx + 2] = 0;
      }
    }
  }

  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "inkscreen-exif-"));
  const jpegPath = path.join(tmpDir, "portrait_exif6.jpg");
  const out2bpp = path.join(tmpDir, "out_2bpp.bin");
  const out1bpp = path.join(tmpDir, "out_1bpp.bin");
  try {
    await sharp(raw, { raw: { width: rawWidth, height: rawHeight, channels: 3 } })
      .withMetadata({ orientation: 6 })
      .jpeg({ quality: 100 })
      .toFile(jpegPath);

    const rgba = await converter.loadImageRgbaWithSharp(jpegPath);
    const pixelAt = (x, y) => {
      const i = (y * converter.SCREEN_WIDTH + x) * 4;
      return [rgba[i], rgba[i + 1], rgba[i + 2]];
    };

    // Letterbox left margin (x=20, y=150) must be white background.
    const [lmR, lmG, lmB] = pixelAt(20, 150);
    assert.ok(lmR > 240 && lmG > 240 && lmB > 240, `Expected white left margin, got [${lmR},${lmG},${lmB}]`);

    // Center-top (x=200, y=50) must be black (rotated from left half).
    const [topR, topG, topB] = pixelAt(200, 50);
    assert.ok(topR < 30 && topG < 30 && topB < 30, `Expected black top half after EXIF rotate, got [${topR},${topG},${topB}]`);

    // Center-bottom (x=200, y=250) must be red (rotated from right half).
    const [botR, botG, botB] = pixelAt(200, 250);
    assert.ok(botR > 200 && botG < 50 && botB < 50, `Expected red bottom half after EXIF rotate, got [${botR},${botG},${botB}]`);

    // Verify CLI succeeds for 2bpp and 1bpp formats.
    for (const [fmt, outPath, expectedLen] of [
      ["2bpp", out2bpp, converter.SIZE_2BPP],
      ["1bpp", out1bpp, converter.SIZE_1BPP],
    ]) {
      const res = spawnSync(process.execPath, [converterPath, jpegPath, outPath, fmt], {
        encoding: "utf8",
      });
      assert.strictEqual(res.status, 0, `CLI failed for ${fmt}: ${res.stderr}`);
      assert.strictEqual(fs.statSync(outPath).size, expectedLen);
    }
    console.log("Live sharp EXIF Orientation=6 portrait test passed");
  } finally {
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
}

function testCoreConversions() {
  const whiteRgba = new Uint8Array(converter.SCREEN_WIDTH * converter.SCREEN_HEIGHT * 4).fill(255);
  const bin1bpp = converter.rgbaTo1bpp(whiteRgba);
  const bin2bpp = converter.rgbaToBwry2bpp(whiteRgba);
  assert.strictEqual(bin1bpp.length, converter.SIZE_1BPP);
  assert.strictEqual(bin2bpp.length, converter.SIZE_2BPP);
  assert.strictEqual(bin1bpp[0], 0xff);
  assert.strictEqual(bin2bpp[0], 0x55); // four white (01) pixels per byte
}

async function main() {
  testCliRejectsInvalidFormats();
  testCoreConversions();
  await testSharpCallsRotateBeforeResize();
  await testExifPortraitOrientationWithRealSharpIfInstalled();
  console.log("All inkscreen_image_converter tests passed");
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
