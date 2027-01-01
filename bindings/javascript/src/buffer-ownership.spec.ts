import test from "ava";
import Zenroom from "./zenroom.js";

test("WASM wrapper clears owned buffers before releasing them", async (t) => {
  const module = await Zenroom({ print: () => {}, printErr: () => {} });
  const factoryPath = require.resolve("./zenroom.js");
  const factory = require.cache[factoryPath];
  if (!factory) throw new Error("Missing test module factory");
  const wrapperPath = require.resolve("./index.js");
  const cachedWrapper = require.cache[wrapperPath];
  const savedFactory = factory.exports;
  const { _malloc: allocate, _free: release } = module;
  const live = new Map<number, number>();
  const allocated: number[] = [];
  const discarded: Array<{ pointer: number; hasData: boolean }> = [];
  let allocationLimit = Infinity;
  module._malloc = (size: number) => {
    if (allocated.length === allocationLimit) return 0;
    const pointer = allocate(size);
    if (!pointer || live.has(pointer)) throw new Error("Unexpected test allocation");
    module.HEAPU8.fill(0xa7, pointer, pointer + size);
    live.set(pointer, size);
    allocated.push(pointer);
    return pointer;
  };
  module._free = (pointer: number) => {
    const size = live.get(pointer);
    if (size === undefined) throw new Error("Unexpected test release");
    const hasData = module.HEAPU8.subarray(pointer, pointer + size).some((byte) => byte !== 0);
    discarded.push({ pointer, hasData });
    live.delete(pointer);
    release(pointer);
  };
  try {
    // Load the regular wrapper against this test's own WASM instance.
    factory.exports = async () => module;
    delete require.cache[wrapperPath];
    const { hashHex, zenroom_exec, zencode_exec } = require(wrapperPath) as typeof import("./index");
    const checkReleased = (count: number) => {
      t.is(allocated.length, count);
      t.deepEqual(discarded.map(({ pointer }) => pointer).sort(), allocated.sort());
      t.true(discarded.every(({ hasData }) => !hasData));
      t.is(live.size, 0);
      allocated.length = discarded.length = 0;
    };

    const { result } = await hashHex("sha256", "616263");
    t.is(result, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    checkReleased(4);

    await t.throwsAsync(async () => {
      try {
        await hashHex("unknownhash", "616263");
      } catch (error) {
        t.is(error.result, "");
        t.true(error.logs.length > 0);
        throw new Error("reported failure");
      }
    }, { message: "reported failure" });
    checkReleased(4);

    allocationLimit = 1;
    await t.throwsAsync(() => hashHex("sha256", "616263"), {
      message: "Cannot allocate Zenroom error buffer",
    });
    checkReleased(1);
    allocationLimit = 3;
    await t.throwsAsync(() => hashHex("sha256", "616263"), {
      message: "Cannot allocate Zenroom input buffer",
    });
    checkReleased(3);

    const { print, printErr, exec_ok, exec_error, onAbort } = module;
    allocationLimit = 0;
    await t.throwsAsync(() => zenroom_exec("print('owned output')"), {
      message: "Cannot allocate Zenroom input buffer",
    });
    checkReleased(0);
    t.is(module.print, print);
    t.is(module.printErr, printErr);
    t.is(module.exec_ok, exec_ok);
    t.is(module.exec_error, exec_error);
    t.is(module.onAbort, onAbort);

    allocationLimit = Infinity;
    t.is((await zenroom_exec("print('owned output')")).result, "owned output\n");
    checkReleased(1);

    const guarded = "Given I have a 'keyring'\nAnd I have a 'string' named 'payload'\n";
    const payload = "caffè € 東京 🚀";
    const inputs = {
      keys: '{"keyring":{"fsp":"QUJD"}}',
      data: JSON.stringify({ payload }),
    };
    for (let i = 0; i < 2; i++) {
      const { result } = await zencode_exec(guarded + "Then print 'payload'", inputs);
      t.deepEqual(JSON.parse(result), { payload });
      checkReleased(3);

      await t.throwsAsync(async () => {
        try {
          await zencode_exec(guarded + "Then print 'missing'", inputs);
        } catch (error) {
          t.is(error.result, "");
          t.true(error.logs.length > 0);
          throw new Error("reported guarded failure");
        }
      }, { message: "reported guarded failure" });
      checkReleased(3);

      allocationLimit = 2;
      await t.throwsAsync(() => zencode_exec(guarded + "Then print 'payload'", inputs), {
        message: "Cannot allocate Zenroom input buffer",
      });
      checkReleased(2);
      allocationLimit = Infinity;
      t.is(module.print, print);
      t.is(module.printErr, printErr);
      t.is(module.exec_ok, exec_ok);
      t.is(module.exec_error, exec_error);
      t.is(module.onAbort, onAbort);
    }

    t.is((await zenroom_exec("print(DATA)", { data: "\ud800" })).result, "\ufffd\n");
    checkReleased(2);
    t.is((await zenroom_exec("print(tostring(DATA == nil))", { data: "" })).result, "true\n");
    checkReleased(2);
    t.is((await zenroom_exec("print(tostring(DATA == nil))", { data: null })).result, "true\n");
    checkReleased(1);
  } finally {
    for (const pointer of live.keys()) release(pointer);
    module._malloc = allocate;
    module._free = release;
    factory.exports = savedFactory;
    delete require.cache[wrapperPath];
    if (cachedWrapper) require.cache[wrapperPath] = cachedWrapper;
  }
});
