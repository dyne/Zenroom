import test from "ava";
import Zenroom from "./zenroom.js";

test.serial("WASM wrapper clears owned buffers before releasing them", async (t) => {
  const module = await Zenroom({ print: () => {}, printErr: () => {} });
  const factoryPath = require.resolve("./zenroom.js");
  const factory = require.cache[factoryPath];
  if (!factory) throw new Error("Missing test module factory");
  const wrapperPath = require.resolve("./index.js");
  const cachedWrapper = require.cache[wrapperPath];
  const savedFactory = factory.exports;
  const { _malloc: allocate, _free: release, cwrap } = module;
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

    const thrown = new Error("test export threw");
    module.cwrap = () => () => { throw thrown; };
    await t.throwsAsync(() => hashHex("sha256", "616263"), { is: thrown });
    module.cwrap = cwrap;
    checkReleased(4);
    t.deepEqual([module.print, module.printErr, module.exec_ok, module.exec_error, module.onAbort],
      [print, printErr, exec_ok, exec_error, onAbort]);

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
    module.cwrap = cwrap;
    factory.exports = savedFactory;
    delete require.cache[wrapperPath];
    if (cachedWrapper) require.cache[wrapperPath] = cachedWrapper;
  }
});

test.serial("WASM wrapper restores callbacks and settles from the full native call", async (t) => {
  const module = await Zenroom({ print: () => {}, printErr: () => {} });
  const factory = require.cache[require.resolve("./zenroom.js")];
  if (!factory) throw new Error("Missing test module factory");
  const wrapperPath = require.resolve("./index.js");
  const cachedWrapper = require.cache[wrapperPath];
  const savedFactory = factory.exports;
  const { cwrap } = module;
  const hooks = ["print", "printErr", "exec_ok", "exec_error", "onAbort"];
  const initialHooks = hooks.map((name) => module[name]);
  const notifications: string[] = [];
  const unavailable = new Error("WASM initialization unavailable");
  const trapped = new Error("WASM execution aborted");
  let starts = 0;
  let mode = "native";

  try {
    factory.exports = async () => {
      starts++;
      if (starts === 1) throw unavailable;
      return module;
    };
    delete require.cache[wrapperPath];
    const { hashHex, zenroom_exec, zencode_exec } = require(wrapperPath) as typeof import("./index");
    const assertRestored = () => t.deepEqual(hooks.map((name) => module[name]), initialHooks);
    const outcomes = await Promise.allSettled([zenroom_exec("print(1)"), zencode_exec("Given nothing")]);
    t.deepEqual(outcomes, [
      { status: "rejected", reason: unavailable },
      { status: "rejected", reason: unavailable },
    ]);
    t.is(starts, 1);
    t.is((await zenroom_exec("print('first result')")).result, "first result\n");
    assertRestored();
    t.is(starts, 2);

    module.cwrap = (...args) => {
      if (mode === "native") return cwrap(...args);
      return (...values: number[]) => {
        const notify = (name: string) => {
          notifications.push(name);
          module[name]();
        };
        if (mode === "late-output") {
          notify("exec_ok");
          module.print("late output\n");
          return 0;
        }
        notify("exec_error");
        notify("onAbort");
        if (mode === "trap") throw trapped;
        notify("exec_ok");
        module.print("discarded stdout\n");
        module.printErr("diagnostics after callbacks");
        if (mode === "buffer") module.HEAPU8[values[2]] = 0x78;
        return 7;
      };
    };

    mode = "late-output";
    t.deepEqual(await zenroom_exec("ignored"), { result: "late output\n", logs: "" });
    t.deepEqual(notifications.splice(0), ["exec_ok"]);
    assertRestored();

    for (const [kind, execute] of [
      ["print", () => zenroom_exec("ignored")],
      ["buffer", () => hashHex("sha256", "616263")],
    ] as const) {
      mode = kind;
      let fulfilled = 0;
      let rejected = 0;
      await execute().then(() => { fulfilled++; }, (error) => {
        rejected++;
        t.deepEqual(error, { status: 7, result: "", logs: "diagnostics after callbacks" });
      });
      t.is(fulfilled, 0);
      t.is(rejected, 1);
      t.deepEqual(notifications.splice(0), ["exec_error", "onAbort", "exec_ok"]);
      assertRestored();
    }

    mode = "trap";
    await t.throwsAsync(() => hashHex("sha256", "616263"), { is: trapped });
    t.deepEqual(notifications.splice(0), ["exec_error", "onAbort"]);
    assertRestored();

    mode = "native";
    const recovered = await zenroom_exec("print('recovered result')");
    t.is(recovered.result, "recovered result\n");
    t.false(recovered.logs.includes("diagnostics after callbacks"));
    t.is(starts, 3);
    assertRestored();
  } finally {
    module.cwrap = cwrap;
    factory.exports = savedFactory;
    delete require.cache[wrapperPath];
    if (cachedWrapper) require.cache[wrapperPath] = cachedWrapper;
  }
});
