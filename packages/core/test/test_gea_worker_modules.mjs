import assert from "node:assert/strict";
import path from "node:path";
import test from "node:test";
import { fileURLToPath, pathToFileURL } from "node:url";
import {
  collectReachableSourceFiles,
  directSourceImports,
  discoverLocalImport,
} from "../scripts/gea-bundle-type-hints.mjs";
import {
  resolveWorkerModules,
  collectWorkerModuleSources,
} from "../scripts/gea-worker-modules.mjs";

// The fixtures are host paths: "/app/x" as is on POSIX, "C:\app\x" on Windows,
// where module resolution answers in that spelling.
const at = (file) => path.resolve(file);

test("worker discovery follows transitive imports once per source", () => {
  const entry = fileURLToPath(new URL("../runtime/ble.ts", import.meta.url));
  const reachable = collectReachableSourceFiles(path.dirname(entry), path.basename(entry));
  assert.ok(reachable.length > directSourceImports(entry).length + 1);
  const visits = [];
  const sources = collectWorkerModuleSources(entry, (file) => {
    visits.push(file);
    return directSourceImports(file);
  });
  assert.deepEqual(visits.sort(), reachable);
  assert.deepEqual([...sources.keys()].sort(), reachable);
});

test("module discovery follows nested native modules and skips unreachable tests", () => {
  const files = new Map([
    [at("/app/main.ts"), 'new Worker("./worker.ts", {type:"module"})'],
    [at("/app/worker.ts"), 'import "./audio.ts"'],
    [at("/app/audio.ts"), 'context.audioWorklet.addModule("./processor.ts")'],
    [at("/app/processor.ts"), 'registerProcessor("pcm", Processor)'],
    [at("/app/unused.test.ts"), "new Worker(dynamicURL)"],
  ]);
  const sources = collectWorkerModuleSources(
    at("/app/main.ts"),
    (file) => (file === at("/app/worker.ts") ? [at("/app/audio.ts")] : []),
    (file) => files.get(file),
  );
  assert.deepEqual([...sources.keys()].sort(), [
    at("/app/audio.ts"),
    at("/app/main.ts"),
    at("/app/processor.ts"),
    at("/app/worker.ts"),
  ]);
});

test("emitted JavaScript import names resolve back to TypeScript source", () => {
  const files = [];
  discoverLocalImport(
    "../runtime/audio-worklet.js",
    fileURLToPath(import.meta.url),
    files,
  );
  assert.deepEqual(files, [
    fileURLToPath(new URL("../runtime/audio-worklet.ts", import.meta.url)),
  ]);
});

test("worker URLs become registry keys without executing their modules on the UI", () => {
  const source =
    "const worker = new Worker(new URL('./agent.ts', import.meta.url), { type: 'module' })";
  const result = resolveWorkerModules(source, at("/app/src/main.ts"));
  assert.equal(result.modules.length, 1);
  assert.equal(result.modules[0].entry, at("/app/src/agent.ts"));
  assert.equal(result.modules[0].kind, "worker");
  // file:///app/src/agent.ts on POSIX.
  const url = pathToFileURL(at("/app/src/agent.ts")).href;
  assert.equal(
    result.code,
    `const worker = new Worker(${JSON.stringify(url)}, { type: 'module' })`,
  );
  assert.equal(
    result.modules[0].symbol,
    resolveWorkerModules(source, at("/app/src/main.ts")).modules[0].symbol,
  );
});

test("AudioWorklet modules preserve surrounding awaits and use their own entries", () => {
  const result = resolveWorkerModules(
    "await context.audioWorklet.addModule(new URL('./pcm.ts', import.meta.url))",
    at("/app/src/main.ts"),
  );
  assert.equal(result.modules[0].kind, "worklet");
  // file:///app/src/pcm.ts on POSIX.
  const url = pathToFileURL(at("/app/src/pcm.ts")).href;
  assert.equal(
    result.code,
    `await context.audioWorklet.addModule(${JSON.stringify(url)})`,
  );
});

test("native discovery rejects URLs it cannot compile", () => {
  assert.throws(
    () => resolveWorkerModules("new Worker(getURL())", "/app/main.ts"),
    /statically resolvable/,
  );
  assert.throws(
    () =>
      resolveWorkerModules(
        'new Worker("https://example.com/worker.js")',
        "/app/main.ts",
      ),
    /relative module URL/,
  );
});

test("unrelated addModule calls and URL construction are unchanged", () => {
  const source =
    'registry.addModule("./module.ts"); const u = new URL("./data", import.meta.url)';
  assert.equal(resolveWorkerModules(source, "/app/main.ts").code, source);
});

test("type imports do not shadow Worker but local values do", () => {
  assert.equal(
    resolveWorkerModules(
      'import type { Worker } from "@geastack/core"; new Worker("./agent.ts")',
      "/app/main.ts",
    ).modules.length,
    1,
  );
  assert.equal(
    resolveWorkerModules(
      'import { type Worker } from "@geastack/core"; new Worker("./agent.ts")',
      "/app/main.ts",
    ).modules.length,
    1,
  );
  const source = "function f(Worker) { return new Worker(getURL()) }";
  assert.equal(resolveWorkerModules(source, "/app/main.ts").code, source);
});

test("cooperative worker loops let the scheduler run without restarting the callback", async () => {
  const { geatscPlugin } = await import("../scripts/gea-worker-modules.mjs");
  const plugin = geatscPlugin.instantiate();
  const transform = (text) => plugin.transformSource({ fileName: "helper.ts", text });
  assert.equal(transform('const label = "for (;;)";'), null);
  const original = `
    let sum = 0, i = 0;
    outer: for (let j = 0; j < 5; j++) {
      if (j === 2) continue outer;
      for (let k = 0; k < 1000; k++) sum += j;
    }
    do i++; while (i < 3);
    while (i < 9) ++i;
    for (const n of [1,2]) sum += n;
    for (const key in { a: 1 }) sum += key.length;
    return [sum, i];
  `;
  const source = transform(`function work() { ${original} }`);
  const [binding] = plugin.capabilities.hostFunctions.keys();
  const { transpile, transpileModule, ScriptTarget } = await import("typescript");
  const fileName = "helper.js";
  const js = plugin.transformSource({ fileName, text: "while (false) break;" });
  const result = transpileModule(js, { fileName, reportDiagnostics: true, compilerOptions: { allowJs: true } });
  assert.deepEqual(result.diagnostics, []);
  assert.match(js, /import .*workers"/);
  let ticks = 0;
  const run = Function(binding, transpile(source, { target: ScriptTarget.ES2022 }) + "\nreturn work();");
  assert.deepEqual(run(() => ++ticks), Function(original)());
  assert.equal(ticks, 5 + 4000 + 3 + 6 + 2 + 1);
});
