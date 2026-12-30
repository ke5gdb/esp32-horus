import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import { Console, DEFAULTS, cleanLine, hzToMhz, mhzToHz, parseStatus, slotProblem } from "../protocol.js";
import { FakeTracker } from "./fake_tracker.js";

async function connected(options) {
  const port = new FakeTracker(options);
  const link = new Console(port, { timeoutMs: 200 });
  await link.open();
  return { port, link };
}

test("frequencies convert exactly", () => {
  assert.equal(mhzToHz("2305.1"), 2305100000);
  assert.equal(mhzToHz("5762"), 5762000000);
  assert.equal(mhzToHz("2305.123456"), 2305123456);
  assert.equal(mhzToHz("2305,1"), 2305100000);
  for (const bad of ["", "abc", "23051", "2305.1234567", "-2305.1", "1e9"]) {
    assert.ok(Number.isNaN(mhzToHz(bad)), bad);
  }
  assert.equal(hzToMhz(2305100000), "2305.100");
  assert.equal(hzToMhz(2305123456), "2305.123456");
  assert.equal(mhzToHz(hzToMhz(5762000001)), 5762000001);
});

test("bad slots are refused", () => {
  const ok = { hz: 2305100000, callsign: "N0CALL-11", attenuation: 28 };
  assert.equal(slotProblem(ok), "");
  assert.equal(slotProblem({ ...ok, hz: 0 }), "");
  for (const change of [{ callsign: "" }, { callsign: "A B" }, { callsign: "A".repeat(16) }, { callsign: "A\r\non" }, { hz: 2600000000 },
    { hz: NaN }, { attenuation: 19 }, { attenuation: 121 }, { attenuation: 20.5 }, { attenuation: NaN }]) {
    assert.notEqual(slotProblem({ ...ok, ...change }), "", JSON.stringify(change));
  }
});

test("defaults and limits match the firmware", () => {
  const main = readFileSync(new URL("../../firmware/main/main.c", import.meta.url), "utf8");
  const slots = [...main.matchAll(/\{(\d{10}), "(\w+)", (\d+)\}/g)]
    .map((m) => ({ hz: Number(m[1]), callsign: m[2], attenuation: Number(m[3]) }));
  assert.deepEqual(slots, DEFAULTS);
  assert.match(main, /hz >= 2200000000 && hz <= 2500000000\) \|\| \(hz >= 5150000000 && hz <= 5925000000/);
});

test("settings are read, changed and checked", async () => {
  const { port, link } = await connected();
  const current = await link.readSettings();
  assert.deepEqual(current, { slots: DEFAULTS, pip: 100 });
  const wanted = structuredClone(current);
  wanted.slots[0].callsign = "N0CALL-1";
  wanted.slots[1].hz = 0;
  wanted.pip = 50;
  assert.deepEqual(await link.writeSettings(wanted, current), wanted);
  assert.deepEqual(port.commands, ["slot", "pip", "slot 1 2305100000 N0CALL-1 28", "slot 2 0 4FSKTEST 50", "pip 50", "slot", "pip"]);
  await link.close();
});

test("nothing is sent if one slot is wrong", async () => {
  const { port, link } = await connected();
  const current = await link.readSettings();
  const wanted = structuredClone(current);
  wanted.slots[0].callsign = "N0CALL";
  wanted.slots[1].hz = 1;
  await assert.rejects(link.writeSettings(wanted, current), /Frequency/);
  assert.equal(port.commands.length, 2);
  await link.close();
});

test("errors, other firmware and silence are reported, and the queue goes on", async () => {
  const { link } = await connected({ replies: { slot: "ERR could not save", trim: "nothing useful" } });
  await assert.rejects(link.command("slot", "slots"), /could not save/);
  await assert.rejects(link.command("nonsense", "x"), /flash the tracker firmware/);
  await assert.rejects(link.command("trim", "trim"), /No answer/);
  assert.match((await link.command("pip", "pip")).line, /^OK pip/);
  await link.close();
});

test("status is understood", async () => {
  const { link } = await connected();
  assert.deepEqual(await link.readStatus(), { connected: true, airborne: true, fix: true, satellites: 8,
    crystalPpm: 1.812, crystalLive: true, temperature: 54, batteryMv: 7512 });
  assert.equal(parseStatus(["crystal +1.800 ppm (not valid), scatter"], "").crystalLive, false);
  await link.close();
});

test("a lost port is reported and ends the command", async () => {
  let lost = false;
  const port = new FakeTracker();
  const link = new Console(port, { onClose: () => { lost = true; } });
  await link.open();
  port.handle = () => port.out.error(new Error("unplugged"));
  await assert.rejects(link.command("slot", "slots"), /connection was lost/);
  assert.ok(lost);
});

test("prompts and colours are removed", () => {
  assert.equal(cleanLine("\x1b[0;32mrf>\x1b[0m rf>OK pip ms=1 "), "OK pip ms=1");
});
