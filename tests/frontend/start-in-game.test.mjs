import { test } from "node:test";
import assert from "node:assert/strict";
import { createLoader } from "./support/load.mjs";

const game = { appId: "620", name: "Portal 2" };
const result = { id: "t1", version: "v1", trainer_name: "Trainer", game_name: "Portal 2", origin: "" };
const job = (state, extra = {}) => ({ id: "j1", trainer_id: "t1", version: "v1", app_ids: ["620"], state, path: "/lib/t1", error: null, ...extra });

/** The module with a backend whose methods are `answers`; `calls` lists what it was asked. */
function start(answers) {
  const calls = [];
  const callable = name => async (...args) => {
    if (!(name in answers)) return undefined;
    calls.push([name, ...args]);
    const answer = answers[name];
    return typeof answer === "function" ? answer(...args) : answer;
  };
  const loader = createLoader({
    globals: { window: { setTimeout: run => setTimeout(run, 0), clearTimeout }, console },
    packages: { "@decky/api": { callable }, react: { useSyncExternalStore: (_, snapshot) => snapshot() } },
  });
  return { calls, ...loader("src/startInGame"), used: loader("src/hooks/useDownloads").usedDownloads };
}
const settle = () => new Promise(resolve => setTimeout(resolve, 50));

test("a downloaded trainer starts once it is in the library, and is not chosen for the game", async () => {
  const states = ["downloading", "done"];
  const { calls, used, downloadAndStart, useStartInGame } = start({
    download_trainer: { success: true, job: job("queued") },
    get_downloads: () => [job(states.shift())],
    get_library: { success: true, directory: "/lib", trainers: [{ id: "e1", path: "/lib/t1", files: ["Trainer.exe", "Readme.txt", "a.ct"] }] },
    manage_trainer: { success: true, path: "/lib/t1/Trainer.exe" },
    start_in_game: { success: true },
  });
  await downloadAndStart(game, "/lib", result);
  await settle();
  assert.deepEqual(calls.at(-1), ["start_in_game", "620", "/lib/t1/Trainer.exe"]);
  assert.ok(used.has("j1"));
  assert.equal(useStartInGame("620").error, "");
});

test("a cancelled download starts nothing, and one with several programs waits for a choice", async () => {
  for (const [state, files] of [["cancelled", ["a.exe"]], ["done", ["a.exe", "b.exe"]]]) {
    const { calls, downloadAndStart, useStartInGame } = start({
      download_trainer: { success: true, job: job("queued") }, get_downloads: [job(state)],
      get_library: { success: true, directory: "/lib", trainers: [{ id: "e1", path: "/lib/t1", files }] }, start_in_game: { success: true },
    });
    await downloadAndStart(game, "/lib", result);
    await settle();
    assert.ok(!calls.some(([name]) => name === "start_in_game"));
    assert.equal(useStartInGame("620").error, "");
  }
});

test("a download that failed belongs to the row it was pressed on", async () => {
  const { downloadAndStart, startFile, useStartInGame } = start({
    download_trainer: { success: true, job: job("queued") }, get_downloads: [job("error", { error: "downloadFailed" })],
    start_in_game: { success: false, error: "gameNotReady" },
  });
  await downloadAndStart(game, "/lib", result);
  await settle();
  assert.equal(useStartInGame("620").row, "t1");
  await startFile("620", "/home/a.exe");
  assert.ok(!useStartInGame("620").row);
});

test("why a start failed is kept for that game only", async () => {
  const { startFile, useStartInGame } = start({ start_in_game: { success: false, error: "gameNotReady" } });
  await startFile("620", "/home/a.exe");
  assert.equal(useStartInGame("620").error, "gameNotReady");
  assert.equal(useStartInGame("400").error, "");
});
