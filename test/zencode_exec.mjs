#!/usr/bin/env node

import fs from "fs";
import { pathToFileURL } from "url";

const [, , wasmPath, scriptFile, confString, keysFile, dataFile, sideloadFile] =
  process.argv;

const wasmUrl = wasmPath
  ? pathToFileURL(wasmPath)
  : new URL("../bindings/javascript/dist/main/zenroom.js", import.meta.url);

function readFiles() {
  const readFile = (name) => name ? fs.readFileSync(name, "utf8") : null;
  const sideload = readFile(sideloadFile);
  return [
    fs.readFileSync(scriptFile, "utf8"), confString ?? null,
    readFile(keysFile), readFile(dataFile), null, sideload ? `lua\n${sideload}` : null,
  ];
}

function readStdin() {
  // The Bats binding tests provide the native zencode-exec input format.
  const [config, ...lines] = fs.readFileSync(0, "utf8").split(/\r?\n/, 6);
  const decode = (line) => line ? Buffer.from(line, "base64").toString("utf8") : null;
  const [script, keys, data, extra, context] = Array.from({ length: 5 }, (_, i) => decode(lines[i]));
  const conf = config ? `${config},logfmt=json` : "logfmt=json";
  return [script, conf, keys, data, extra, context];
}

const args = wasmPath ? readFiles() : readStdin();
const createModule = (await import(wasmUrl.href)).default;
const module = await createModule();
module.exec_ok = () => {};
module.exec_error = () => {};
module.print = (text) => process.stdout.write(text);
module.printErr = (text) => console.error(text);
process.exitCode = module.ccall(
  "zencode_exec",
  "number",
  ["string", "string", "string", "string", "string", "string"],
  args,
);
