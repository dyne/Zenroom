import test from "ava";
import { readFileSync } from "node:fs";
import { resolve } from "node:path";
import { zenroom_exec, zencode_exec } from "./index";

type Fixture = {
  name: string;
  language: "lua" | "zencode";
  script: string;
  conf?: string;
  data?: object;
  status: number;
  buffer_status?: number;
  stdout: string;
  diagnostic?: string;
  forbidden?: string[];
};

const fixtures: Fixture[] = JSON.parse(readFileSync(
  resolve(__dirname, "../../../../test/fixtures/execution-status.json"), "utf8"
));

test("host execution outcome/fixture count", (t) => {
  t.is(fixtures.length, 10);
});

for (const fixture of fixtures) {
  test(`host execution outcome/${fixture.name}`, async (t) => {
    const execute = fixture.language === "lua" ? zenroom_exec : zencode_exec;
    const request = execute(fixture.script, {
      conf: fixture.conf,
      data: fixture.data && JSON.stringify(fixture.data),
    });
    const outcome = await request.then(
      (value) => ({ status: 0, ...value }),
      (error) => ({ status: error.status, result: error.result, logs: error.logs }),
    );
    // The executor normalizes native initialization failures to 1.
    const nativeStatus = fixture.buffer_status ?? fixture.status;
    t.is(outcome.status, nativeStatus);
    t.is(outcome.result, nativeStatus === 0 ? fixture.stdout : "");
    if (fixture.diagnostic) t.true(outcome.logs.includes(fixture.diagnostic));
    else t.false(outcome.logs.includes("[!]"));
    for (const marker of fixture.forbidden ?? []) {
      t.false(outcome.logs.includes(marker));
      t.false(outcome.result.includes(marker));
    }
  });
}

test("host execution outcome/recovery on the cached module", async (t) => {
  t.is((await zenroom_exec("print('first result')")).result, "first result\n");
  await zenroom_exec("print('discarded prefix')\nerror('private failure')").then(
    () => t.fail("expected failure"),
    (error) => {
      t.is(error.status, 1);
      t.is(error.result, "");
      t.false(error.logs.includes("private failure"));
    },
  );
  const recovered = await zenroom_exec("print('recovered result')");
  t.is(recovered.result, "recovered result\n");
  t.false(recovered.logs.includes("Lua script error"));
});
