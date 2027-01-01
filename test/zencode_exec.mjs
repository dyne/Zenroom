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
  const decode = (line) => {
    if (!line) return null;
    if (line.length % 4 !== 0 || !/^[A-Za-z0-9+/]+={0,2}$/.test(line)) {
      console.error("Invalid input base64 encoding");
      process.exit(1);
    }
    return Buffer.from(line, "base64").toString("utf8");
  };
  const [script, keys, data, extra, context] = Array.from({ length: 5 }, (_, i) => decode(lines[i]));
  const conf = config ? `${config},logfmt=json` : "logfmt=json";
  return [script, conf, keys, data, extra, context];
}

const args = wasmPath ? readFiles() : readStdin();
const createModule = (await import(wasmUrl.href)).default;
const module = await createModule();
const callbacks = [];
module.exec_ok = () => callbacks.push("ok");
module.exec_error = () => callbacks.push("error");
module.onAbort = () => callbacks.push("abort");
module.print = (text) => process.stdout.write(text);
module.printErr = (text) => console.error(text);
process.exitCode = module.ccall(
  "zencode_exec",
  "number",
  ["string", "string", "string", "string", "string", "string"],
  args,
);
if (process.env.ZENROOM_TEST_CALLBACKS_FILE) {
  fs.writeFileSync(process.env.ZENROOM_TEST_CALLBACKS_FILE, JSON.stringify(callbacks));
}
