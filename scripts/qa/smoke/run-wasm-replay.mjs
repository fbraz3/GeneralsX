#!/usr/bin/env node
/**
 * Run a GeneralsX Zero Hour replay (.rep) headlessly in Node.js using the WebAssembly build.
 *
 * Usage:
 *   node scripts/qa/smoke/run-wasm-replay.mjs <replay.rep> [--runtime path/to/GeneralsXZH.js]
 *        [--zh-dir /path/to/GeneralsZH] [--gen-dir /path/to/Generals] [--user-data /path/to/UserData]
 *        [--checkpoint-frame 100|200] [--expect-crc hex]
 */

import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { pathToFileURL } from "node:url";

function parseArgs(argv) {
  const args = {
    replay: "",
    runtime: "",
    zhDir: process.env.CNC_GENERALS_ZH_PATH || "",
    genDir: process.env.CNC_GENERALS_PATH || "",
    userData: "",
    ignoreSyncErrors: false,
    perfStats: false,
    // GeneralsX @feature Captain97r 01/12/2026 Check frame 100 by default and frame 200 for a 60 Hz replay.
    checkpointFrame: "100",
    expectCrc: "",
  };
  for (let i = 2; i < argv.length; i++) {
    const arg = argv[i];
    if (arg === "--runtime" && argv[i + 1]) args.runtime = argv[++i];
    else if (arg === "--zh-dir" && argv[i + 1]) args.zhDir = argv[++i];
    else if (arg === "--gen-dir" && argv[i + 1]) args.genDir = argv[++i];
    else if (arg === "--user-data" && argv[i + 1]) args.userData = argv[++i];
    else if (arg === "--ignore-sync-errors") args.ignoreSyncErrors = true;
    else if (arg === "--perf-stats") args.perfStats = true;
    else if (arg === "--expect-crc" && argv[i + 1]) args.expectCrc = argv[++i].replace(/^0x/i, "").toUpperCase();
    else if (arg === "--checkpoint-frame") {
      args.checkpointFrame = argv[++i];
      if (args.checkpointFrame !== "100" && args.checkpointFrame !== "200") {
        console.error("ERROR: --checkpoint-frame requires 100 (30 Hz) or 200 (60 Hz).");
        process.exit(2);
      }
    }
    else if (!arg.startsWith("-") && !args.replay) args.replay = arg;
  }
  return args;
}

function hasRetailBig(dir) {
  try {
    return (
      fs.existsSync(dir) &&
      fs.statSync(dir).isDirectory() &&
      fs.readdirSync(dir).some((f) => f.toLowerCase().endsWith(".big") && f.toLowerCase() !== "generalsx.big")
    );
  } catch {
    return false;
  }
}

function firstValidGameDir(candidates) {
  for (const dir of candidates) {
    if (dir && hasRetailBig(dir)) {
      return path.resolve(dir);
    }
  }
  return "";
}

function firstExistingDir(candidates) {
  for (const dir of candidates) {
    if (dir && fs.existsSync(dir) && fs.statSync(dir).isDirectory()) {
      return path.resolve(dir);
    }
  }
  return "";
}

const opts = parseArgs(process.argv);
if (!opts.replay || !fs.existsSync(opts.replay)) {
  console.error(`Usage: node run-wasm-replay.mjs <replay.rep> [--runtime GeneralsXZH.js] [--checkpoint-frame 100|200]`);
  process.exit(2);
}

const home = os.homedir();
const zhDir = firstValidGameDir([
  opts.zhDir,
  path.join(home, "GeneralsX", "GeneralsZH"),
  path.join(home, "GeneralsX", "data", "GeneralsZH"),
]);
const genDir = firstValidGameDir([
  opts.genDir,
  path.join(home, "GeneralsX", "Generals"),
  path.join(home, "GeneralsX", "data", "Generals"),
]);
if (!zhDir) {
  console.error("ERROR: Could not locate Zero Hour game data directory (set CNC_GENERALS_ZH_PATH or --zh-dir).");
  process.exit(2);
}

const runtimePath = path.resolve(
  opts.runtime ||
    (fs.existsSync("build/webgpu/GeneralsMD/GeneralsXZH.js")
      ? "build/webgpu/GeneralsMD/GeneralsXZH.js"
      : "GeneralsXZH.js")
);
const runtimeDir = path.dirname(runtimePath);
const generalsxBigCandidates = [
  path.join(runtimeDir, "generalsx.big"),
  path.join(runtimeDir, "..", "generalsx.big"),
  path.resolve("build/webgpu/generalsx.big"),
];
const generalsxBigPath = generalsxBigCandidates.find((p) => fs.existsSync(p)) || "";

const userDataHost = firstExistingDir([
  opts.userData,
  path.join(home, "Library", "Application Support", "GeneralsX", "GeneralsZH"),
  path.join(home, ".local", "share", "GeneralsX", "GeneralsZH"),
]);

const replayAbs = path.resolve(opts.replay);
const replayName = path.basename(replayAbs);
const vfsUserData = "/home/web_user/.local/share/GeneralsX/GeneralsZH";
const vfsReplayPath = `${vfsUserData}/Replays/${replayName}`;

const cleanup = () => {};
process.on("exit", cleanup);
process.on("uncaughtException", (err) => {
  cleanup();
  console.error("Uncaught WASM replay exception:", err?.message || err);
  if (err?.stack) console.error(err.stack.split("\n").slice(0, 8).join("\n"));
  process.exit(1);
});

const { default: createGeneralsX } = await import(pathToFileURL(runtimePath).href);
globalThis.generalsXLanHostIP = 0x0a000001;
const wasmPath = path.join(runtimeDir, "GeneralsXZH.wasm");
const dataPath = path.join(runtimeDir, "GeneralsXZH.data");

let exitCode = 0;
let sawReplayMismatch = false;
let observedCheckpointCrc = "";
const inspectLogLine = (line) => {
  if (typeof line !== "string") return;
  if (line.includes("REPLAY_CRC_MISMATCH") || line.includes("REPLAY_CRC_NOT_VERIFIED")) {
    sawReplayMismatch = true;
    exitCode = 1;
  }
  const checkpoint = line.match(/REPLAY_CRC_CHECKPOINT\s+frame=(\d+)\s+inGame=0x([0-9A-Fa-f]{8})/)
    || line.match(/CRC Mismatch in Frame (\d+) \(ignored\) InGame:([0-9A-Fa-f]{8})/);
  if (checkpoint && checkpoint[1] === opts.checkpointFrame && !observedCheckpointCrc) {
    observedCheckpointCrc = checkpoint[2].toUpperCase();
  }
  const m = line.match(/(?:GameMain\(\) returned with code|Exiting with code)\s+(-?\d+)/);
  if (m) {
    const code = Number.parseInt(m[1], 10);
    if (!Number.isNaN(code) && code !== 0) {
      exitCode = code;
    }
  }
};

const engineArgs = ["-headless", "-quickstart", "-noshellmap"];
if (opts.ignoreSyncErrors) {
  engineArgs.push("-ignoreReplaySyncErrors");
}
if (opts.perfStats) {
  engineArgs.push("-perfStats");
}
engineArgs.push("-replay", vfsReplayPath);

const startMs = performance.now();
const finalizeExitCode = (runtimeCode = 0) => {
  const elapsedSec = ((performance.now() - startMs) / 1000).toFixed(2);
  console.log(`WASM replay wall time: ${elapsedSec} s`);
  let finalCode = runtimeCode !== 0 ? runtimeCode : (exitCode || (sawReplayMismatch ? 1 : 0));
  if (finalCode === 0 && !observedCheckpointCrc) {
    console.error(`ERROR: Replay exited 0 without observing a Frame ${opts.checkpointFrame} REPLAY_CRC_CHECKPOINT.`);
    finalCode = 1;
  }
  if (opts.expectCrc) {
    if (!observedCheckpointCrc) {
      console.error(`ERROR: Expected Frame ${opts.checkpointFrame} InGame CRC 0x${opts.expectCrc}, but no Frame ${opts.checkpointFrame} checkpoint was observed.`);
      finalCode = 1;
    } else if (observedCheckpointCrc !== opts.expectCrc) {
      console.error(`ERROR: Frame ${opts.checkpointFrame} InGame CRC mismatch: got 0x${observedCheckpointCrc}, expected 0x${opts.expectCrc}`);
      finalCode = 1;
    } else {
      console.log(`VERIFIED Frame ${opts.checkpointFrame} InGame CRC: 0x${observedCheckpointCrc}`);
    }
  }
  return finalCode;
};

await createGeneralsX({
  arguments: engineArgs,
  wasmBinary: fs.existsSync(wasmPath) ? fs.readFileSync(wasmPath) : undefined,
  print(text) {
    inspectLogLine(text);
    console.log(text);
  },
  printErr(text) {
    inspectLogLine(text);
    console.error(text);
  },
  getPreloadedPackage(name) {
    const p = path.join(runtimeDir, path.basename(name));
    const buf = fs.readFileSync(fs.existsSync(p) ? p : dataPath);
    return buf.buffer.slice(buf.byteOffset, buf.byteOffset + buf.byteLength);
  },
  locateFile(file) {
    return path.join(runtimeDir, file);
  },
  preRun: [
    (instance) => {
      const { FS, NODEFS } = instance;
      FS.mkdirTree("/GeneralsZH");
      if (generalsxBigPath && !fs.existsSync(path.join(zhDir, "generalsx.big"))) {
        FS.mkdirTree("/GeneralsZH_host");
        FS.mount(NODEFS, { root: zhDir }, "/GeneralsZH_host");
        for (const entry of fs.readdirSync(zhDir)) {
          FS.symlink(`/GeneralsZH_host/${entry}`, `/GeneralsZH/${entry}`);
        }
        FS.writeFile("/GeneralsZH/generalsx.big", fs.readFileSync(generalsxBigPath));
      } else {
        FS.mount(NODEFS, { root: zhDir }, "/GeneralsZH");
      }

      if (genDir) {
        FS.mkdirTree("/Generals");
        FS.mount(NODEFS, { root: genDir }, "/Generals");
      }

      FS.mkdirTree(`${vfsUserData}/Replays`);
      FS.mkdirTree(`${vfsUserData}/Maps`);
      if (userDataHost && fs.existsSync(path.join(userDataHost, "Maps"))) {
        FS.mount(NODEFS, { root: path.join(userDataHost, "Maps") }, `${vfsUserData}/Maps`);
      }
      FS.writeFile(vfsReplayPath, fs.readFileSync(replayAbs));
    },
  ],
  onExit(code) {
    cleanup();
    process.exit(finalizeExitCode(code));
  },
});

cleanup();
process.exit(finalizeExitCode(0));
