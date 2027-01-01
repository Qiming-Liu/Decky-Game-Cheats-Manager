import { test } from "node:test";
import assert from "node:assert/strict";
import { createLoader } from "./support/load.mjs";

const job = state => ({ id: "j1", trainer_id: "t1", version: "", app_ids: ["620"], state, path: "/lib/t1", error: null, started_at: 1 });

/** The module with a backend whose methods are `answers`, and Steam's launch options in `steam.options`. */
function start(answers, options = "") {
  const steam = { options }, toasts = [];
  const all = {
    get_settings: { allow_multiple: false, skip_launcher_check: false, proton_log: false },
    get_launcher: { success: true, path: "/lib/.gcm.bat", legacy: [], home: "/home/deck" },
    get_library: { success: true, directory: "/lib", trainers: [{ id: "e1", name: "Trainer", path: "/lib/t1", files: ["Trainer.exe"] }] },
    manage_trainer: { success: true, path: "/lib/t1/Trainer.exe" },
    get_downloads: [job("done")],
    ...answers,
  };
  const callable = name => async (...args) => typeof all[name] === "function" ? all[name](...args) : all[name];
  const details = () => ({ strLaunchOptions: steam.options, strShortcutLaunchOptions: "", strShortcutExe: "" });
  const loader = createLoader({
    globals: {
      window: { setTimeout, clearTimeout, setInterval, clearInterval, SteamClient: undefined }, console, setTimeout, clearTimeout,
      SteamClient: { Apps: {
        RegisterForAppDetails: (_, callback) => { setTimeout(() => callback(details()), 0); return { unregister() {} }; },
        SetAppLaunchOptions: (_, value) => { steam.options = value; },
        SetShortcutLaunchOptions: (_, value) => { steam.options = value; },
      } },
    },
    packages: {
      "@decky/api": { callable, toaster: { toast: toast => toasts.push(toast) } },
      react: { useSyncExternalStore: (_, snapshot) => snapshot(), useEffect() {}, useCallback: value => value, useState: value => [value, () => {}] },
      "@decky/ui": {},
    },
  });
  return { steam, toasts, ...loader("src/chooseDownload"), used: loader("src/hooks/useDownloads").usedDownloads };
}

test("a trainer whose page was left before the download ended is chosen for the game", async () => {
  const { steam, toasts, used, chooseWhenDone } = start({}, "MANGOHUD=1 %command%");
  await chooseWhenDone("j1", "620", "Portal 2");
  assert.match(steam.options, /PROTON_REMOTE_DEBUG_CMD=.*t1.*Trainer\.exe/);
  assert.match(steam.options, /MANGOHUD=1/);
  assert.ok(used.has("j1"));
  assert.equal(toasts.length, 1);
});

test("a download that failed after its page was left is reported, once and only then", async () => {
  const failed = { ...job("error"), trainer_name: "Trainer", error: "connection_failed" };
  const { toasts, used, gamePageOpened, chooseWhenDone } = start({ get_downloads: [failed] });
  await chooseWhenDone("j1", "620", "Portal 2");
  assert.equal(toasts.length, 1);
  assert.match(toasts[0].title, /Trainer/);
  assert.ok(toasts[0].body);
  assert.ok(!used.has("j1"));
  const close = gamePageOpened("620");
  await chooseWhenDone("j1", "620", "Portal 2");
  assert.equal(toasts.length, 1);
  close();
});

test("an open page, a cancelled download, a table and several programs are left alone", async () => {
  const library = files => ({ success: true, directory: "/lib", trainers: [{ id: "e1", name: "T", path: "/lib/t1", files }] });
  for (const [answers, open] of [[{}, true], [{ get_downloads: [job("cancelled")] }], [{ get_library: library(["a.ct"]) }],
    [{ get_library: library(["a.exe", "b.exe"]) }]]) {
    const { steam, used, gamePageOpened, chooseWhenDone } = start(answers, "-novid");
    const close = open ? gamePageOpened("620") : undefined;
    await chooseWhenDone("j1", "620", "Portal 2");
    assert.equal(steam.options, "-novid");
    assert.ok(!used.has("j1"));
    close?.();
  }
});
