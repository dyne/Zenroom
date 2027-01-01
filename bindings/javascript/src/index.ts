import Zenroom from "./zenroom.js";

type ZenroomProps = {
  data?: string | null;
  keys?: string | null;
  conf?: string | null;
  extra?: string | null;
  context?: string | null;
};

type ZenroomResult = {
  result: string;
  logs: string;
};

const ignoreNotification = () => {};

const loadModule = async () => {
  // Emscripten keeps these callbacks after initialization. The active call
  // supplies the destination, and stdout's line ending is added here.
  let module;
  const print = (text: string) => {
    if (module?.print !== print) module?.print?.(text + "\n");
  };
  const printErr = (text: string) => {
    if (module?.printErr !== printErr) module?.printErr?.(text);
  };
  module = await Zenroom({ print, printErr });
  return module;
};

let modulePromise: ReturnType<typeof loadModule> | undefined;

const getModule = () => {
  if (!modulePromise) {
    modulePromise = loadModule().catch((error) => {
      modulePromise = undefined;
      throw error;
    });
  }
  return modulePromise;
};

const DEFAULT_STDOUT_BYTES = 64 * 1024;
const DEFAULT_STDERR_BYTES = 64 * 1024;

const readCString = (heap: Uint8Array, ptr: number, maxBytes: number): string => {
  let end = ptr;
  const limit = ptr + maxBytes;
  while (end < limit && heap[end] !== 0) {
    end += 1;
  }
  return new TextDecoder().decode(heap.subarray(ptr, end));
};

const releaseBuffer = (module, pointer: number, size: number) => {
  module.HEAPU8.fill(0, pointer, pointer + size);
  module._free(pointer);
};

type OwnedBuffer = { pointer: number; size: number };

const allocateBuffer = (module, owned: OwnedBuffer[], size: number, label: string): number => {
  const pointer = module._malloc(size);
  if (!pointer) throw new Error(`Cannot allocate Zenroom ${label} buffer`);
  owned.push({ pointer, size });
  return pointer;
};

// Include the C terminator. TextEncoder emits a replacement character for
// an unpaired UTF-16 surrogate.
const utf8BufferSize = (input: string): number => {
  let bytes = 1;
  for (let i = 0; i < input.length; i++) {
    const unit = input.charCodeAt(i);
    if (unit < 0x80) {
      bytes++;
    } else if (unit < 0x800) {
      bytes += 2;
    } else {
      const next = input.charCodeAt(i + 1);
      if (unit >= 0xd800 && unit <= 0xdbff && next >= 0xdc00 && next <= 0xdfff) {
        bytes += 4;
        i++;
      } else {
        bytes += 3;
      }
    }
  }
  if (bytes > 0xffffffff) throw new RangeError("Zenroom input is too large");
  return bytes;
};

const invoke = (
  module,
  name: string,
  argTypes: string[],
  args: Array<string | number | null>,
  owned: OwnedBuffer[]
): number => {
  const exec = module.cwrap(name, "number", argTypes.map(() => "number"));
  const encoder = new TextEncoder();
  const marshalled = args.map((value, index) => {
    if (argTypes[index] !== "string") return value;
    if (value == null) return 0;
    const input = String(value);
    const size = utf8BufferSize(input);
    const pointer = allocateBuffer(module, owned, size, "input");
    const heap = module.HEAPU8;
    const end = pointer + size - 1;
    const { read, written } = encoder.encodeInto(input, heap.subarray(pointer, end));
    if (read !== input.length || written !== size - 1 || end >= heap.length)
      throw new Error("Cannot encode complete Zenroom input");
    heap[end] = 0;
    return pointer;
  });
  return exec(...marshalled);
};

const callApi = async (
  name: string,
  argTypes: string[],
  args: Array<string | number | null>,
  buffers?: { stdoutBytes: number; stderrBytes: number }
): Promise<ZenroomResult> => {
  let pending = getModule();
  let Module = await pending;
  while (pending !== modulePromise) {
    pending = getModule();
    Module = await pending;
  }
  const owned: OwnedBuffer[] = [];
  const { print, printErr, exec_ok, exec_error, onAbort } = Module;
  let result = "";
  let logs = "";
  let aborted = false;
  let status: number;
  try {
    Module.print = (text: string) => { result += text; };
    Module.printErr = (text: string) => { logs += text; };
    // Native notifications can precede further output or disagree with
    // each other. The synchronous return value decides the outcome.
    Module.exec_ok = ignoreNotification;
    Module.exec_error = ignoreNotification;
    Module.onAbort = () => { aborted = true; };

    if (buffers) {
      const { stdoutBytes, stderrBytes } = buffers;
      const stdoutPtr = allocateBuffer(Module, owned, stdoutBytes, "output");
      const stderrPtr = allocateBuffer(Module, owned, stderrBytes, "error");
      Module.HEAPU8.fill(0, stdoutPtr, stdoutPtr + stdoutBytes);
      Module.HEAPU8.fill(0, stderrPtr, stderrPtr + stderrBytes);
      status = invoke(Module, name, [...argTypes, "number", "number", "number", "number"],
        [...args, stdoutPtr, stdoutBytes, stderrPtr, stderrBytes], owned);
      if (status === 0) result = readCString(Module.HEAPU8, stdoutPtr, stdoutBytes);
      logs += readCString(Module.HEAPU8, stderrPtr, stderrBytes);
    } else {
      status = invoke(Module, name, argTypes, args, owned);
    }

  } catch (error) {
    // A real Emscripten abort throws. A nonzero native return can also
    // notify onAbort, but leaves the module available for the next call.
    if (aborted) modulePromise = undefined;
    throw error;
  } finally {
    Module.print = print;
    Module.printErr = printErr;
    Module.exec_ok = exec_ok;
    Module.exec_error = exec_error;
    Module.onAbort = onAbort;
    for (const { pointer, size } of owned) releaseBuffer(Module, pointer, size);
  }

  if (status !== 0) throw { status, result: "", logs };
  return { result, logs };
};

const callBufferApi = (
  name: string,
  argTypes: string[],
  args: Array<string | number | null>,
  stdoutBytes: number = DEFAULT_STDOUT_BYTES,
  stderrBytes: number = DEFAULT_STDERR_BYTES
): Promise<ZenroomResult> => callApi(name, argTypes, args, { stdoutBytes, stderrBytes });

const callPrintApi = (
  name: string,
  argTypes: string[],
  args: Array<string | number | null>
): Promise<ZenroomResult> => callApi(name, argTypes, args);

const trimTrailingNewline = ({ result, logs }: ZenroomResult): ZenroomResult => ({
  result: result.replace(/\n$/, ""),
  logs,
});

const zenroomExecToBuf = async (
  lua: string,
  props?: ZenroomProps
): Promise<ZenroomResult> => {
  const { data = null, keys = null, extra = null, context = null, conf = null } = { ...props };
  return await callBufferApi(
    "zenroom_exec_tobuf",
    ["string", "string", "string", "string", "string", "string"],
    [lua, conf, keys, data, extra, context]
  );
};

const isSafeIdentifier = (value: string): boolean => /^[A-Za-z0-9_]+$/.test(value);

const isHex = (value: string): boolean =>
  value.length % 2 === 0 && /^[0-9a-fA-F]*$/.test(value);

export const bytesToHex = (bytes: Uint8Array): string =>
  Array.from(bytes, (byte) => byte.toString(16).padStart(2, "0")).join("");

export const hexToBytes = (hex: string): Uint8Array => {
  if (!isHex(hex)) {
    throw new Error("Invalid hex string");
  }
  const out = new Uint8Array(hex.length / 2);
  for (let i = 0; i < hex.length; i += 2) {
    out[i / 2] = parseInt(hex.slice(i, i + 2), 16);
  }
  return out;
};

export const utf8ToHex = (value: string): string =>
  bytesToHex(new TextEncoder().encode(value));

export const hexToUtf8 = (hex: string): string =>
  new TextDecoder().decode(hexToBytes(hex));

export const zencode_exec = async (
  zencode: string,
  props?: ZenroomProps
): Promise<ZenroomResult> => {
  const { data = null, keys = null, extra = null, context = null, conf = null } = { ...props };
  return await callPrintApi(
    "zencode_exec",
    ["string", "string", "string", "string", "string", "string"],
    [zencode, conf, keys, data, extra, context]
  );
};

export const zenroom_exec = async (
  lua: string,
  props?: ZenroomProps
): Promise<ZenroomResult> => {
  const { data = null, keys = null, extra = null, context = null, conf = null } = { ...props };
  return await callPrintApi(
    "zenroom_exec",
    ["string", "string", "string", "string", "string", "string"],
    [lua, conf, keys, data, extra, context]
  );
};

export const zenroom_hash_init = async (
  hash_type: string
): Promise<ZenroomResult> => {
  return await callPrintApi("zenroom_hash_init", ["string"], [hash_type]);
};

export const zenroom_hash_update = async (
  hash_ctx: string,
  buffer: string
): Promise<ZenroomResult> => {
  return await callPrintApi("zenroom_hash_update", ["string", "string", "number"], [hash_ctx, buffer, buffer.length]);
};

export const zenroom_hash_final = async (
  hash_ctx: string
): Promise<ZenroomResult> => {
  return await callPrintApi("zenroom_hash_final", ["string"], [hash_ctx]);
};

export const zenroom_hash = async (
  hash_type: string,
  ab: string
): Promise<ZenroomResult> => {
  const bytesChunkSize = 1024 * 64;
  let ctx = await zenroom_hash_init(hash_type);
  let i = 0;
  for (i = 0; i < ab.length; i += bytesChunkSize) {
    const upperLimit =
      i + bytesChunkSize > ab.length ? ab.length : i + bytesChunkSize;
    const i8a = ab.slice(i, upperLimit);
    ctx = await zenroom_hash_update(ctx.result, i8a);
  }
  return await zenroom_hash_final(ctx.result);
};

export const hashHex = async (
  hashType: string,
  msgHex: string
): Promise<ZenroomResult> => {
  if (!isHex(msgHex)) {
    throw new Error("Invalid hex string");
  }
  return trimTrailingNewline(
    await callBufferApi("zenroom_hash_hex_tobuf", ["string", "string"], [hashType, msgHex])
  );
};

export const pbkdf2Hex = async (
  hashType: string,
  passwordHex: string,
  saltHex: string,
  iterations: number,
  keylen: number
): Promise<ZenroomResult> => {
  if (!isHex(passwordHex) || !isHex(saltHex)) {
    throw new Error("Invalid hex string");
  }
  return trimTrailingNewline(
    await callBufferApi(
      "zenroom_pbkdf2_hex_tobuf",
      ["string", "string", "string", "number", "number"],
      [hashType, passwordHex, saltHex, iterations, keylen]
    )
  );
};

export const signKeygenHex = async (
  algo: string,
  rngseed: string | null = null
): Promise<ZenroomResult> =>
  trimTrailingNewline(
    await callBufferApi("zenroom_sign_keygen_tobuf", ["string", "string"], [algo, rngseed])
  );

export const signPubgenHex = async (
  algo: string,
  keyHex: string
): Promise<ZenroomResult> => {
  if (!isHex(keyHex)) {
    throw new Error("Invalid hex string");
  }
  return trimTrailingNewline(
    await callBufferApi("zenroom_sign_pubgen_tobuf", ["string", "string"], [algo, keyHex])
  );
};

export const signCreateHex = async (
  algo: string,
  keyHex: string,
  msgHex: string
): Promise<ZenroomResult> => {
  if (!isHex(keyHex) || !isHex(msgHex)) {
    throw new Error("Invalid hex string");
  }
  return trimTrailingNewline(
    await callBufferApi("zenroom_sign_create_tobuf", ["string", "string", "string"], [algo, keyHex, msgHex])
  );
};

export const signVerifyHex = async (
  algo: string,
  pubkeyHex: string,
  msgHex: string,
  sigHex: string
): Promise<ZenroomResult> => {
  if (!isHex(pubkeyHex) || !isHex(msgHex) || !isHex(sigHex)) {
    throw new Error("Invalid hex string");
  }
  return trimTrailingNewline(
    await callBufferApi(
      "zenroom_sign_verify_tobuf",
      ["string", "string", "string", "string"],
      [algo, pubkeyHex, msgHex, sigHex]
    )
  );
};

export const merkleRootHex = async (
  leavesHex: string[],
  hashType: string = "sha256"
): Promise<ZenroomResult> => {
  if (!isSafeIdentifier(hashType)) {
    throw new Error("Invalid hash type");
  }
  if (!Array.isArray(leavesHex) || leavesHex.length === 0) {
    throw new Error("Expected at least one leaf");
  }
  if (leavesHex.some((leaf) => !isHex(leaf))) {
    throw new Error("Invalid hex string");
  }
  const leavesLua = leavesHex.map((leaf) => `O.from_hex('${leaf}')`).join(", ");
  const script = `local MT = require'crypto_merkle'
local leaves = {${leavesLua}}
print(MT.create_merkle_root(leaves, '${hashType}'):hex())`;
  return trimTrailingNewline(await zenroomExecToBuf(script));
};

export const merkleProofVerifyHex = async (
  proofHex: string[],
  position: number,
  rootHex: string,
  leafCount: number,
  hashType: string = "sha256"
): Promise<ZenroomResult> => {
  if (!isSafeIdentifier(hashType)) {
    throw new Error("Invalid hash type");
  }
  if (!isHex(rootHex) || proofHex.some((leaf) => !isHex(leaf))) {
    throw new Error("Invalid hex string");
  }
  const proofLua = proofHex.map((leaf) => `O.from_hex('${leaf}')`).join(", ");
  const script = `local MT = require'crypto_merkle'
local proof = {${proofLua}}
local ok = MT.verify_proof(proof, ${position}, O.from_hex('${rootHex}'), ${leafCount}, '${hashType}')
print(ok and '1' or '0')`;
  return trimTrailingNewline(await zenroomExecToBuf(script));
};

export const zencode_valid_input = async (
  zencode: string,
  props?: ZenroomProps
): Promise<ZenroomResult> => {
  return await callPrintApi("zencode_valid_input", ["string", "string", "string", "string", "string"], [zencode, null, props?.keys, props?.data, null]);
};

export const introspect = async (zencode: string, props?: ZenroomProps) => {
  try {
    const { result } = await zencode_valid_input(zencode, props);
    return JSON.parse(result).CODEC;
  } catch (e) {
    let err: string;
    if (e.logs) {
      const heap = JSON.parse(e.logs)
        .filter((l: string) => l.startsWith("J64 HEAP:"))
        .map((l: string) => l.replace("J64 HEAP:", "").trim())[0];
      if (heap) {
        return Buffer.from(heap, "base64").toString("utf-8");
      }
      err = e.logs;
    }
    throw new Error("Failed to introspect zencode: " + (err ?? e.msg) );
  }
};

export const zencode_valid_code = async (
  zencode: string,
  conf: string | null = null,
  strict: number = 1
): Promise<ZenroomResult> => {
  return await callPrintApi("zencode_valid_code", ["string", "string", "number"], [zencode, conf, strict]);
};

export const safe_zencode_valid_code = async (
  zencode: string,
  conf: string | null = null
): Promise<ZenroomResult> => {
  return zencode_valid_code(zencode, conf, 0);
}

export const decode_error = (err: {result: string, logs: string}): string => {
  const errorPrefix = '[!]';
  const tracePrefix = 'J64 TRACE: ';
  try {
    const jsonError = JSON.parse(err.logs);
    const res = jsonError
      .reduce((acc: string[], l: string) => {
        if (l.startsWith(errorPrefix)) acc.push(l);
        if (l.startsWith(tracePrefix)) {
          const base64Trace = l.substring(tracePrefix.length);
          const binaryTrace = atob(base64Trace);
          const bytesTrace = new Uint8Array(binaryTrace.length);
          for (let i=0; i<binaryTrace.length; i++) {
            bytesTrace[i] = binaryTrace.charCodeAt(i);
          }
          const decoder = new TextDecoder("utf-8");
          const stringTrace = decoder.decode(bytesTrace.buffer);
          const jsonTrace = JSON.parse(stringTrace);
          acc.push(
            ...jsonTrace.
              reduce((inAcc: string[], l: string) => {
                if (l.startsWith(errorPrefix)) inAcc.push(l);
                return inAcc;
              },
              [] as string[]
            )
          )
        }
        return acc;
      },
      [] as string[]
    );
    return JSON.stringify(res);
  } catch {
    return err.logs;
  }
}

export const zencode_get_statements = async (
  scenario: string | null = null
): Promise<ZenroomResult> => {
  return await callPrintApi("zencode_get_statements", ["string"], [scenario]);
};

export const recipeExec = async (
  name: string,
  data: string | null = null
): Promise<ZenroomResult> => {
  if (!/^[A-Za-z0-9._]+$/.test(name)) {
    throw new Error("Invalid recipe name");
  }
  return callBufferApi(
    "zenroom_recipe_exec_tobuf",
    ["string", "string", "string", "string", "string", "string"],
    [name, null, "{}", data, null, null]
  );
};
