// DO NOT BREAK / 别改坏
//
// Everything that was fixed once, or that the plugin's owner decided, and that a
// later change could undo without anyone noticing. Read this file before changing
// the plugin, and run it before every build.
//
//  1. A new compatibility fix, a workaround or a rule of the owner gets its test
//     here, in the same commit. All of them: Wine and Proton, Game Mode, ARM,
//     Cheat Engine, other plugins, the look of a page.
//  2. The comment above a test says what goes wrong without the fix, for whom,
//     and since which version. The test's name says what must stay true.
//  3. Undo the fix once and see the test fail. A test that cannot fail protects nothing.
//  4. A test that fails after a change means the change breaks something players
//     rely on. Change the code, not the test, unless the rule itself was dropped.
//  5. What only a real device can show goes on the list at the end of this file.
//     Go through that list before a release.
//
// 以前修好的兼容问题，还有定下来的规矩，都放在这个文件里。
//  1. 以后每修一个兼容问题、每定一条规矩，都要同时在这里加一条测试。
//  2. 测试上面的注释写清楚：没有这个修复会出什么问题、影响谁、从哪个版本开始。
//  3. 加完要把修复撤掉试一次，测试必须报错。
//  4. 改了代码以后这里报错，就是改坏了以前的东西：改代码，不要改测试。
//  5. 只能在真机上看的，写在文件最后的清单里，发布前逐条试。
//
// Fixes with tests in other files stay there; what they cover is listed at the end.
//
// The Cheat Engine part needs lua5.3; the trainer part needs MinGW-w64, Wine and
// Xvfb. Without them those tests are skipped. DO_NOT_BREAK=all, as in CI, makes a
// missing tool a failure.
import { after, before, describe, test } from "node:test";
import assert from "node:assert/strict";
import { execFile, spawn, spawnSync } from "node:child_process";
import { cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { createLoader } from "./frontend/support/load.mjs";

const ROOT = fileURLToPath(new URL("../", import.meta.url));
const read = name => readFileSync(path.join(ROOT, name), "utf8");
const has = tool => spawnSync("sh", ["-c", `command -v ${tool}`]).status === 0;
/** Why tests are skipped without a tool, or false when they must run. */
const without = (...tools) => {
  const missing = tools.filter(tool => !has(tool));
  return missing.length && process.env.DO_NOT_BREAK !== "all" ? `needs ${missing.join(", ")}` : false;
};
const temporary = mkdtempSync(path.join(tmpdir(), "do-not-break-"));
after(() => rmSync(temporary, { recursive: true, force: true, maxRetries: 5 }));

// ---------------------------------------------------------------- Quick Access and pages

/** Loads a view with stand-ins for React and Steam; components of @decky/ui are plain names. */
function views({ modules = {}, globals = {}, ui = {}, api = {}, state = value => value } = {}) {
  const jsx = (type, props) => ({ type, props });
  const react = {
    useState: initial => [state(typeof initial === "function" ? initial() : initial), () => {}],
    useRef: current => ({ current }), useMemo: make => make(), useCallback: run => run,
    useEffect: () => {}, useLayoutEffect: () => {}, useSyncExternalStore: (_, snapshot) => snapshot(),
  };
  return createLoader({
    globals: { window: { setTimeout, clearTimeout }, console, ...globals },
    packages: {
      react, "react/jsx-runtime": { jsx, jsxs: jsx, Fragment: "Fragment" },
      "@decky/ui": new Proxy({ useQuickAccessVisible: () => true, ...ui }, { get: (known, name) => known[name] ?? name }),
      "@decky/api": { callable: () => async () => ({ success: true }), ...api },
    },
    modules,
  });
}
/** Every element of a tree in reading order, with the components of the plugin called. */
function* elements(node) {
  if (Array.isArray(node)) { for (const child of node) yield* elements(child); return; }
  if (node === null || typeof node !== "object") { if (typeof node === "string") yield node; return; }
  if (typeof node.type === "function") { yield* elements(node.type(node.props)); return; }
  yield node;
  yield* elements(node.props?.children);
}

describe("Quick Access and pages", () => {
  // The owner's order (1.0.7): the trainers downloaded before are an option of their own, between
  // searching and choosing a file, with the list behind it; Cheat Engine comes last.
  test("what can be started beside a running game, in the owner's order", () => {
    const en = JSON.parse(read("src/locales/en.json"));
    const trainer = { id: "t", name: "Portal 2 Trainer", version: "v1", files: ["a.exe"], path: "/t" };
    const page = shown => {
      const loader = views({ state: value => value === "" ? shown : value, modules: {
        "src/hooks/useLibrary.ts": { useLibrary: () => ({ library: { success: true, trainers: [trainer], directory: "/l" }, loading: false, refresh() {} }) },
        "src/startInGame.ts": { useStartInGame: () => ({ starting: false, error: "" }), rowOf: (item, file) => `${item.id}:${file}` },
      } });
      return [...elements(loader("src/views/InGame").default({ game: { appId: "620", name: "Portal 2" } }))];
    };
    const texts = items => items.filter(item => typeof item === "string");
    const options = [en.searchTitle, en.startDownloaded, en.startFile, en.startCheatEngine];
    assert.deepEqual(texts(page("")).filter(text => options.includes(text)), options);
    assert.ok(!page("").includes(trainer.name), "the list is not on the first page");
    assert.ok(page("downloaded").includes(trainer.name), "the list is behind its option");
    // Going back left a controller with nothing chosen: the option it came from takes the focus.
    assert.match(read("src/views/InGame.tsx"), /if \(page \|\| !left\) return;.*?focusFirst\(options\[left\]\.current\)/s);
  });

  // Under a list of results the reason was off the screen: the button just came back as if
  // nothing had happened (1.0.7). It stands below the row that was pressed.
  test("why a start beside the game failed stands below its own row", () => {
    const en = JSON.parse(read("src/locales/en.json"));
    const trainer = id => ({ id, trainer_id: id, name: `Trainer ${id}`, trainer_name: `Trainer ${id}`, version: "v1", origin: "", files: ["x64.exe", "x86.exe"] });
    const texts = (page, row, trainers) => {
      const loader = views({ state: value => value === "" ? page : value, modules: {
        "src/hooks/useLibrary.ts": { useLibrary: () => ({ library: { success: true, trainers, directory: "/l" }, loading: false, refresh() {} }) },
        "src/hooks/useTrainerSearch.ts": { useTrainerSearch: () => ({ results: ["a", "b", "c"].map(trainer), searched: true }) },
        "src/startInGame.ts": { useStartInGame: () => ({ starting: false, error: "startFailed", row }), rowOf: (item, file) => `${item.id}:${file}` },
      } });
      return [...elements(loader("src/views/InGame").default({ game: { appId: "620", name: "Portal 2" } }))].filter(item => typeof item === "string");
    };
    const order = (shown, ...parts) => assert.deepEqual(shown.filter(text => parts.includes(text)), parts);
    order(texts("search", "b", []), "Trainer a", "Trainer b", en.startFailed, "Trainer c");
    order(texts("downloaded", "a:x64.exe", [trainer("a")]), "x64.exe", en.startFailed, "x86.exe");
    assert.ok(!texts("downloaded", "b", [trainer("a")]).includes(en.startFailed), "a search result's failure looks like a downloaded trainer's");
    for (const page of ["", "search", "downloaded"]) // A start without a row: at the end, once.
      assert.equal(texts(page, "", [trainer("a")]).filter(text => text === en.startFailed).length, 1, page || "first page");
  });

  // "Dead Cells v1.9-v35 Plus 13 Trai…" stood there twice: 64 and 32 bit looked the same (1.0.7).
  test("the programs of one trainer can be told apart", () => {
    assert.match(read("src/views/InGame.tsx"), /whole=\{!only\}/);
    assert.match(read("src/views/InGame.tsx"), /whole \? \{ overflowWrap: "anywhere" \}/);
  });

  // The owner's rule (1.0.7): the line that shows how to open a game's page (Library >
  // menu button > DeckyGCM) stays at the very top of the Quick Access panel. It used to
  // slip below "Running now", and to disappear while a table was in use.
  test("how to open a game's page is the first thing in Quick Access, whatever runs", () => {
    const game = { appId: "620", name: "Portal 2", programs: [] };
    for (const [what, running] of [["no game", undefined], ["a game", game], ["a trainer", { ...game, programs: ["/t/a.exe"] }],
      ["a table", { ...game, programs: ["/t/a.ct"], table: "/t/a.ct" }]]) {
      const loader = views({ modules: {
        "src/hooks/useRunningTable.ts": { useRunningGame: () => running },
        "src/views/AdaptiveNavGlyph.tsx": { NAV_BUTTON: {}, NAV_GLYPH_CSS: "", NavGlyph: "NavGlyph" },
        "src/views/InGame.tsx": { __esModule: true, default: () => "InGame" },
        "src/views/TablePanel.tsx": { __esModule: true, default: () => "TablePanel" },
        "src/views/TrainerStatus.tsx": { __esModule: true, default: () => "TrainerStatus" },
      } });
      const shown = [...elements(loader("src/views/Settings").default())].flatMap(item =>
        typeof item === "string" ? ["InGame", "TablePanel", "TrainerStatus", "DeckyGCM"].filter(name => item === name)
          : item.type === "NavGlyph" ? ["hint"] : item.props?.className === "gcm-panel-link" ? ["link"] : []);
      assert.deepEqual(shown.slice(0, 2), ["hint", "DeckyGCM"], `${what}: ${shown}`);
      if (running) assert.ok(shown.includes("InGame"), what);
    }
  });

  // Quick Access must not open Steam's dialogs (1.0.7). Without a window they open nothing; in
  // the menu's own window they are centred on all of it, of which the screen shows less than
  // half: the test build notice covered the panel and its only button was off the screen.
  test("Quick Access asks in the panel, never in a dialog", async () => {
    for (const view of ["Settings", "TablePanel", "TestBuildNotice", "InGame", "TrainerStatus", "PanelNote"])
      assert.doesNotMatch(read(`src/views/${view}.tsx`), /showModal|ModalRoot|ConfirmModal/, view);
    assert.match(read("src/views/TablePanel.tsx"), /askTable\(t, table, trust\.code, true\)/);

    const ran = [];
    let opened = 0;
    const loader = views({ api: { callable: () => async () => ({ success: true }) }, ui: { showModal: () => { opened++; } }, modules: {
      "src/hooks/useRunningTable.ts": { useRunningGame: () => undefined },
      "src/views/AdaptiveNavGlyph.tsx": { NAV_BUTTON: {}, NAV_GLYPH_CSS: "", NavGlyph: "NavGlyph" },
    } });
    const { showNote, endNote } = loader("src/views/PanelNote");
    const panel = () => [...elements(loader("src/views/Settings").default())];
    const button = label => panel().find(item => item.type === "DialogButton" && [item.props.children].flat().includes(label));
    const note = { title: "Q", content: "why", confirm: { label: "Yes", run: () => { ran.push("yes"); } }, cancel: { label: "No", run: () => { ran.push("no"); } } };
    showNote(note);
    const shown = panel();
    assert.ok(shown.findIndex(item => item.type === "NavGlyph") < shown.indexOf("Q"), "how to open a page stays first");
    assert.ok(!shown.some(item => item.props?.className === "gcm-panel-link"), "nothing else is shown until it is answered");
    button("No").props.onClick();
    assert.ok(!panel().includes("Q"));
    showNote(note);
    button("Yes").props.onClick();
    // B on a note without a choice confirms it, and a second press does nothing.
    const only = { title: "N", content: "", confirm: { label: "OK", run: () => { ran.push("ok"); } } };
    showNote(only);
    panel().find(item => item.props?.onCancelButton).props.onCancelButton();
    endNote(only, "confirm");
    // One that is replaced counts as refused, or a question would never be answered.
    showNote(note); showNote(only); endNote(only, "confirm");
    assert.deepEqual(ran, ["no", "yes", "ok", "no", "ok"]);

    // The answer is recorded before the panel comes back and reads it.
    let record;
    showNote({ ...only, confirm: { label: "OK", run: () => new Promise(resolve => { record = resolve; }) } });
    button("OK").props.onClick();
    assert.ok(panel().includes("N"));
    record();
    await new Promise(resolve => setTimeout(resolve, 0));
    assert.ok(!panel().includes("N"));

    const { askTable } = loader("src/views/confirmTable");
    void askTable(loader("src/utils/i18n").translations("en"), "/t/a.ct", [], true);
    assert.equal(opened, 0);
    void askTable(loader("src/utils/i18n").translations("en"), "/t/a.ct", []);
    assert.equal(opened, 1, "on a page it stays a dialog");
  });

  // A controller that loses the focused element falls into the menu beside the page. A row
  // must stay focusable while the plugin works, and only ignore presses (1.0.7).
  test("a disabled row keeps its place for a controller and ignores presses", () => {
    const { Row } = views()("src/views/shell/Row");
    let pressed = 0;
    for (const disabled of [false, true]) {
      const main = [...elements({ type: Row, props: { title: "T", disabled, onActivate: () => { pressed++; } } })]
        .find(item => item.props?.className === "gcm-row-main");
      assert.ok(main?.props.onActivate, `disabled: ${disabled}`);
      main.props.onActivate();
    }
    assert.equal(pressed, 1);
  });

  // An error cut off after a few words hides the hint that helps, such as the VPN one (1.0.7).
  test("why something failed is shown whole", () => {
    const { Row } = views()("src/views/shell/Row");
    const style = wrap => [...elements({ type: Row, props: { title: "T", description: "why", wrap } })]
      .find(item => item.props?.children === "why").props.style;
    assert.equal(style(true).WebkitLineClamp, undefined);
    // Any other hint gets a second line: on a tablet's narrow page English ones were cut off.
    assert.equal(style(false).WebkitLineClamp, 2);
    for (const wrap of [true, false]) assert.equal(style(wrap).whiteSpace, undefined);
    assert.match(read("src/views/modifiers/JobRow.tsx"), /wrap=\{job\.state === "error"\}/);
  });

  // DroidDeck (Android) only runs Decky 3, which has no findVar. The first builds of
  // 1.0.7 asked for it and the DeckyGCM entry was missing from the game menu there,
  // the only way to a game's page.
  test("the game menu entry is found on Decky 3 too", () => {
    class LibraryMenu { render() {} }
    const createElement = function () { return { navigator: null }; };
    createElement.toString = () => "e=>jsx(X,{...e,navigator:n})";
    const named = Object.assign(() => {}, { toString: () => "()=>c().LibraryContextMenu" });
    const patched = [];
    const ui = {
      findModuleByExport: filter => filter(named) ? { a: named, b: createElement } : undefined,
      fakeRenderComponent: factory => factory === createElement ? { type: LibraryMenu } : undefined,
      afterPatch: target => { patched.push(target); return { unpatch() {} }; },
    };
    const load = createLoader({ globals: { console, window: {} },
      packages: { react: {}, "react/jsx-runtime": { jsx: () => ({}), jsxs: () => ({}) }, "@decky/ui": ui, "@decky/api": { callable: () => async () => ({}) } } });
    load("src/patch").default();
    assert.deepEqual(patched, [LibraryMenu.prototype]);
  });

  // The descriptions beside the switches get one line of 255 pixels on the game's page
  // and end in "…" when they are longer (1.0.5 to 1.0.7-test5).
  test("the settings' one-line descriptions fit in three languages", () => {
    const width = text => [...text].reduce((sum, char) => sum + (char.codePointAt(0) > 0x2e7f ? 12 : 6.4), 0);
    for (const language of ["en", "zh-CN", "zh-TW"]) {
      const texts = JSON.parse(read(`src/locales/${language}.json`));
      for (const key of ["allowMultipleHint", "skipLauncherCheckHint", "protonLogHint", "autoAttachHint"]) {
        assert.ok(width(texts[key]) <= 258, `${language} ${key}: ${width(texts[key])}`);
      }
    }
  });

  // Rule of the owner (1.0.7): choosing a trainer opens the DeckyGCM folder.
  test("a trainer is picked from the library folder", async () => {
    const load = createLoader({ globals: { console }, packages: { "@decky/api": { callable: () => async () => ({ success: true, path: "/x", home: "/root" }) } } });
    const { trainerFolder } = load("src/utils/picker");
    assert.equal(await trainerFolder("/root/DeckyGCM"), "/root/DeckyGCM");
    assert.equal(await trainerFolder(undefined), "/root");
    assert.match(read("src/views/Modifiers.tsx"), /openFilePicker\(FileSelectionType\.FILE, await trainerFolder\(library\?\.directory\)/);
    assert.match(read("src/views/InGame.tsx"), /openFilePicker\(FileSelectionType\.FILE, await trainerFolder\(directory\)/);
  });

  // DroidDeck's home is /root, and its /home is empty: pickers opened there showed nothing (1.0.7).
  test("file pickers open where the player's files are", () => {
    const { pickerStart } = createLoader({ globals: { console } })("src/domain/paths");
    assert.deepEqual(["/home/deck", "/var/home/bazzite", "", "/root"].map(pickerStart), ["/home", "/home", "/home", "/root"]);
    for (const view of ["Modifiers", "InGame", "CommonSettings", "LogPanel"]) assert.doesNotMatch(read(`src/views/${view}.tsx`), /"\/home"/, view);
  });
});

// ---------------------------------------------------------------- Windows in Game Mode

/** launchCheck with a game whose window list the test changes; `focused` records what was brought forward. */
function gameMode(windows, options = "") {
  const timers = [], focused = [], asked = [], called = [];
  let lifetime;
  const loader = createLoader({
    globals: {
      console, setTimeout,
      window: { setTimeout, clearTimeout, setInterval: run => timers.push(run), clearInterval: id => { timers[id - 1] = undefined; } },
      SteamClient: {
        Apps: { RegisterForAppDetails: (_, tell) => { setTimeout(() => tell({ strLaunchOptions: options })); return { unregister() {} }; } },
        GameSessions: { RegisterForAppLifetimeNotifications: tell => { lifetime = tell; return { unregister() {} }; } },
      },
      SteamUIStore: { WindowStore: { SetFocusedAppWindowID: (_, id) => focused.push(id) } },
    },
    packages: { react: {}, "@decky/api": { callable: name => async (...args) => {
      called.push(name);
      if (name === "get_game_window") { asked.push(args[1]); return { success: true, ...windows.now }; }
      return name === "get_launcher" ? { success: true, path: "/home/deck/DeckyGCM/.gcm.bat", legacy: [], home: "/home/deck" } : { success: true };
    } } },
  });
  const settle = () => new Promise(resolve => setTimeout(resolve, 20));
  return { ...loader("src/launchCheck"), focused, asked, called, settle, game: bRunning => lifetime({ unAppID: 620, bRunning }),
    look: async () => { for (const run of timers) run?.(); await settle(); } };
}
const LAUNCHED = "PROTON_REMOTE_DEBUG_CMD='/home/deck/DeckyGCM/.gcm.bat a.exe' %command%";

describe("Windows in Game Mode", () => {
  // A trainer or Cheat Engine that opens after the game takes the screen (1.0.4).
  // Only once: later the player switches on purpose.
  test("the game comes back to the front once when its trainer opens over it", async () => {
    const windows = { now: { game: 1, focused: 2, trainer_in_front: true, trainer_windows: [2] } };
    const mode = gameMode(windows, LAUNCHED);
    mode.default();
    mode.game(true);
    await mode.settle();
    await mode.look();
    await mode.look();
    assert.deepEqual(mode.focused, [1]);
  });

  // gamescope keeps showing the trainer while its message box is behind it. The box
  // blocks the trainer, which then looks frozen (1.0.5).
  test("a trainer's hidden message box is brought forward, and the trainer after it", async () => {
    const windows = { now: { game: 1, focused: 1, trainer_windows: [2] } };
    const mode = gameMode(windows, LAUNCHED);
    mode.default();
    mode.game(true);
    await mode.settle();
    windows.now = { game: 1, focused: 2, trainer_in_front: true, hidden_dialog: 3, trainer_windows: [2, 3] };
    await mode.look();
    windows.now = { game: 1, focused: 3, dialog_in_front: true, trainer_windows: [2, 3] };
    await mode.look();
    windows.now = { game: 1, focused: 1, trainer_windows: [2] };
    await mode.look();
    assert.deepEqual(mode.focused.filter(id => id !== 1), [3, 2]);
  });

  // The same for a trainer started while the game runs. The first builds of 1.0.7 left
  // these out: only the trainers of the launch options were followed.
  test("message boxes of a trainer started beside the running game come forward too", async () => {
    const windows = { now: { game: 1, focused: 2, trainer_in_front: true, hidden_dialog: 3, trainer_windows: [2, 3] } };
    const mode = gameMode(windows);
    mode.default();
    await mode.followStartedBeside("620", "/t/one.exe");
    await mode.followStartedBeside("620", "/t/two.exe");
    await mode.look();
    assert.deepEqual([...mode.asked.at(-1)], ["/t/one.exe", "/t/two.exe"]);
    assert.deepEqual(mode.focused, [3]);
    // Every start beside the game goes through `started`, which follows it.
    const source = read("src/startInGame.ts");
    assert.match(source, /async function started\(appId.*?\n  void followStartedBeside\(appId, path\)/s);
    assert.match(source, /started\(appId, path, await startInGame\(appId, path\)\)/);
    assert.match(source, /await startCheatEngineInGame\(appId\);\n  await started\(/);
    mode.game(false);
    await mode.look();
    assert.deepEqual(mode.focused, [3], "nothing is followed once the game has ended");
  });
});

// ---------------------------------------------------------------- Launch options

describe("Launch options", () => {
  const domain = createLoader({ globals: { console } });

  // Every value a version ever wrote has to be recognized for good, or it stays in the
  // player's launch options for ever. 1.0.5 wrote 1; since 1.0.7 it is -unwind, which
  // leaves out nine tenths of a log of hundreds of megabytes.
  test("the Proton log an earlier version turned on can still be turned off", () => {
    const { setProtonLog } = domain("src/domain/trainerCommand");
    for (const value of ["1", "-unwind"]) assert.equal(setProtonLog(`PROTON_LOG=${value} %command%`, false, true).value, "", value);
    assert.equal(setProtonLog("PROTON_LOG=1 %command%", false, false).value, "PROTON_LOG=1 %command%", "the player's own stays");
  });

  // Test builds turn Proton's log on with the trainers. Hundreds of megabytes stayed
  // in the home folder until the same game was started again. Rule of the owner
  // (1.0.7): when a game ends, such logs older than a day go. Which ones, and that
  // the player's own stay, is in backend/test_proton_log.py.
  test("old Proton logs are cleaned up when a game ends, not when it starts", async () => {
    const mode = gameMode({ now: {} });
    mode.default();
    mode.game(true);
    await mode.settle();
    assert.ok(!mode.called.includes("clean_proton_logs"));
    mode.game(false);
    await mode.settle();
    assert.equal(mode.called.filter(name => name === "clean_proton_logs").length, 1);
  });

  // DroidDeck-Bionic, a second Proton of DroidDeck (Android), starts only the game: the
  // trainer never opened and nothing said why. Players then opened it by hand, in a
  // prefix of its own, where it finds no game (1.0.7).
  test("a Proton that cannot start trainers is marked as unsupported", () => {
    const { isCompatToolUnsupported } = domain("src/domain/compatTool");
    for (const name of ["DroidDeck-Bionic 12.8 r34", "DroidDeck-Bionic 14.1 r104", "Steam Linux Runtime 3.0 (sniper)", "GE-Proton11-6",
      "DroidDeck-Bionic 12.8 r34 (兼容)", "GE-Proton11-5 (兼容)", "Proton Hotfix (兼容)"]) {
      assert.ok(isCompatToolUnsupported(name), name);
    }
    for (const name of ["DroidDeck-Proton 11-19.12 (兼容)", "GE-Proton11-12", "Proton Experimental"]) assert.ok(!isCompatToolUnsupported(name), name);
  });

  // decky-lsfg-vk 0.15 moved its command from ~/lsfg to ~/.lsfg. With the old one in the
  // launch options the game does not start (1.0.7). Finding it is in backend/test_custom_options.py.
  test("the frame generation preset knows both places of its command", () => {
    const { presets } = JSON.parse(read("py_modules/data/custom-options.json"));
    const lsfg = presets.find(item => item.preset === "lsfg");
    assert.deepEqual([lsfg.definitions, lsfg.earlier], [["~/.lsfg"], ["~/lsfg"]]);
    const { setOptionEnabled } = domain("src/domain/custom");
    const option = { id: "preset-lsfg", name: "", preset: "lsfg", definitions: ["~/.lsfg"], other: ["~/lsfg"] };
    assert.equal(setOptionEnabled("~/lsfg %command%", option, true), "~/.lsfg %command%");
  });

  // Unreal and Godot games take -Name=value. Such words were refused, and missing from
  // the "User launch options" row (1.0.7).
  test("game arguments with a value after = are options like any other", () => {
    const { detectedOption } = domain("src/domain/custom");
    const { parseLaunchOptionDefinitions } = domain("src/domain/definitions");
    const words = ["-ResX=1920", "-windowed", "--rendering-driver=vulkan"];
    assert.deepEqual([...detectedOption(`%command% ${words.join(" ")}`, [], "1").definitions], words);
    assert.equal(parseLaunchOptionDefinitions("--x=1")?.length, 1);
    for (const text of ["-a=$(id)", "-=1"]) assert.equal(parseLaunchOptionDefinitions(text), undefined, text);
  });

  // The frontend refuses what the launcher script cannot be given; the backend has to
  // agree, or a file that can never be used stays in the list (1.0.7).
  test("both sides refuse the same characters in a program's path", () => {
    const { launcherCommand } = domain("src/domain/trainerCommand");
    const python = /re\.search\(r'(\[.*?\])', path\)/.exec(read("py_modules/library_settings.py"))[1];
    for (const char of ['%', '"', ":", "\\", "\n", "&", " ", "'", "游", "~"]) {
      const refused = new RegExp(python).test(`/t/a${char}b.exe`);
      const run = () => launcherCommand("/home/deck/DeckyGCM/.gcm.bat", [`/t/a${char}b.exe`]);
      if (refused) assert.throws(run, undefined, char); else assert.doesNotThrow(run, char);
    }
  });
});

// ---------------------------------------------------------------- Cheat Engine

/** Runs the bridge in a stand-in Cheat Engine; returns what the scenario emitted by name. */
let runs = 0;
function bridge(scenario) {
  const folder = path.join(temporary, `bridge-${++runs}`);
  mkdirSync(folder);
  const result = spawnSync("lua5.3", ["tests/support/cheat-engine.lua", "resources/decky_gcm.lua", scenario, folder],
    { cwd: ROOT, encoding: "utf8" });
  assert.equal(result.status, 0, result.stderr || String(result.error));
  const log = path.join(folder, "bridge.log");
  return { log: existsSync(log) ? readFileSync(log, "utf8") : "", ...Object.fromEntries(result.stdout.split("\n").filter(Boolean).map(line => {
    const [name, value] = [line.slice(0, line.indexOf("\t")), line.slice(line.indexOf("\t") + 1)];
    return [name, value.startsWith("{") ? JSON.parse(value) : value];
  })) };
}

describe("Cheat Engine", { skip: without("lua5.3") }, () => {
  // Cheat Engine's own error for "12x" skips every pcall and the timer is never started
  // again: the panel stayed dead until the game was restarted (up to 1.0.6).
  test("a value that is no number is refused, and Cheat Engine keeps answering", () => {
    for (const bad of ["12x", "", "abc", "1/0", "99999999999999999999999"]) {
      const { state } = bridge(`entry{ID=1}; start(); tick(); send('"id":1,"value":"${bad}"'); tick();
        send('"id":1,"active":true'); tick(); emitState()`);
      assert.equal(state.last_n, 2, `"${bad}" silenced the bridge`);
    }
    const { state } = bridge(`entry{ID=1}; entry{ID=2,Type=vtSingle}; entry{ID=3,Type=vtString}; start(); tick();
      send('"id":1,"value":"12x"'); send('"id":2,"value":"2,5"'); send('"id":3,"value":"12x"'); tick(); emitState()`);
    assert.deepEqual(state.entries.map(item => item.error), ["invalid", "", ""]);
    assert.deepEqual(state.entries.map(item => item.value), ["5", "2,5", "12x"]);
  });

  // Cheat Engine's Lua constants are one lower than the codes it reports, so each failure
  // showed the reason of its neighbour (up to 1.0.6).
  test("why an entry cannot be switched on is Cheat Engine's own reason", () => {
    const { state } = bridge(`entry{ID=1,Type=11,fails=9}; entry{ID=2,Type=11,fails=11}; start(); tick();
      send('"id":1,"active":true'); send('"id":2,"active":true'); tick(); emitState()`);
    assert.deepEqual(state.entries.map(item => item.reason), ["afAOBNotFound", "afDLLInjectionFailure"]);
    const panel = read("src/views/TablePanel.tsx");
    for (const { reason } of state.entries) assert.ok(panel.includes(`${reason}: t.`), `the panel has no text for ${reason}`);
  });

  // With a large table on a handheld, ticks one after the other left Cheat Engine no time
  // to read taps and keys: its dialogs seemed dead (1.0.5).
  test("the bridge waits at least as long as its last look at the table took", () => {
    const { waits } = bridge(`entry{ID=1}; start(); local look = getAddressList
      getAddressList = function() CPU = CPU + 1; return look() end; tick(); emit("waits", TIMER.Interval)`);
    assert.ok(Number(waits) >= 1000, waits);
  });

  // Rewriting the whole table every second took time from the game (1.0.6). The plugin
  // takes the file's age as a sign of life, so three numbers in three files belong together.
  test("the state is written when it changes, and often enough to count as alive", () => {
    const { writes, later } = bridge(`entry{ID=1}; start(); for i = 1, 8 do tick() end; emit("writes", WRITES)
      NOW = NOW + 5; tick(); emit("later", WRITES)`);
    // The first ticks still learn the process list.
    assert.ok(Number(writes) <= 2, writes);
    assert.equal(Number(later), Number(writes) + 1);
    const heartbeat = Number(/STATE_HEARTBEAT_SECONDS = (\d+)/.exec(read("resources/decky_gcm.lua"))[1]);
    const fresh = Number(/^STATE_FRESH = (\d+)/m.exec(read("py_modules/ct_bridge.py"))[1]);
    const frozen = Number(/^FROZEN_AFTER = ([\d.]+)/m.exec(read("py_modules/ce_watch.py"))[1]);
    const noReply = JSON.parse(read("src/data/timing.json")).table_no_reply_after_seconds;
    assert.ok(heartbeat < fresh && heartbeat < frozen && fresh < noReply, `${heartbeat} < ${fresh}, ${frozen} < ${noReply}`);
  });

  // Newer Cheat Engine versions stop a table's Lua with a question the game hides (1.0.4).
  // Turned off twice, as autorun scripts run in no fixed order.
  test("the check that stops older tables stays off", () => {
    const { early, late } = bridge(`start(); emit("early", SAFETY); SAFETY = true; tick(); emit("late", SAFETY)`);
    assert.deepEqual([early, late], ["false", "false"]);
  });

  // Tables such as Moonlight Peaks' shrink Cheat Engine to a strip with every text cut off (1.0.6).
  test("a Cheat Engine window taller than wide is widened; others are left alone", () => {
    const { strip, wide } = bridge(`FORMS = {{Visible=true,Width=174,Height=674,ClassName="TMainForm"}}; start(); tick(); emit("strip", FORMS[1].Width)
      FORMS[1] = {Visible=true,Width=900,Height=674}; tick(); emit("wide", FORMS[1].Width)`);
    assert.equal(strip, "1078");
    assert.equal(wide, "900");
  });

  // Cheat Engine prints a table's errors in a window the game hides (1.0.5).
  test("errors of a table's own Lua, and failed injections, reach the panel", () => {
    const { state } = bridge(`local out = { Lines = { Text = "" } }
      FORMS = {{Visible=false}, {ClassName="TfrmLuaEngine", mOutput=out}}; start(); tick()
      out.Lines.Text = 'Library Injection failed or invalid module\\n[string "local a"]:3: attempt to index nil\\nstack traceback:\\n'; tick(); emitState()`);
    assert.match(state.script_error.text, /:3: attempt to index nil/);
    assert.match(state.injection_error.text, /Injection failed/);
  });

  // The 64-bit Cheat Engine sees no modules of a 32-bit game under Proton: every
  // "Game.exe+offset" address failed (1.0.5). Once only: starting it takes seconds.
  test("a 32-bit game gets the 32-bit Cheat Engine, once, through the starter", () => {
    const { run, closed, stays, tries } = bridge(`ENV.GCM_STARTER = "Z:\\\\s.exe"; TARGET64 = false; start(); tick()
      emit("run", RUN[1]); emit("closed", CLOSED); CLOSED = false; RUN_CODE = 1; PID = 8; for i = 1, 3 do tick() end
      emit("stays", CLOSED); emit("tries", #RUN)`);
    assert.deepEqual([run, closed, stays, tries], ["Z:\\s.exe --ce-i386", "true", "false", "2"]);
    assert.equal(bridge(`ENV.GCM_STARTER = "s"; start(); tick(); emit("tries", #RUN)`).tries, "0");
  });

  // Cheat Engine's monoscript.lua makes a timer in the thread of a table's async script.
  // Timers made there froze Cheat Engine within a second (1.0.7).
  test("a timer made in another thread is made on the main thread", () => {
    const { thread, where, same, main } = bridge(`local main, made = true, {}
      inMainThread = function() return main end
      synchronize = function(run) local before = main; main = true; run(); main = before end
      local plain = createTimer; createTimer = function(...) made[#made + 1] = { main, select("#", ...), (...) }; return plain(...) end
      start(); local count = #made; main = false; local timer = createTimer(500, nil)
      emit("thread", #made - count); emit("where", made[#made][1]); emit("same", timer == TIMER and made[#made][2] == 2 and made[#made][3] == 500)
      main = true; createTimer(20); emit("main", #made - count)`);
    assert.deepEqual([thread, where, same, main], ["1", "true", "true", "2"]);
  });

  // Code run inside Cheat Engine never came back under ARM64 Wine: Cheat Engine and the game
  // froze when a 32-bit game was attached (1.0.5).
  test("the bridge runs no code inside Cheat Engine", () => {
    const code = read("resources/decky_gcm.lua").replace(/--.*$/gm, "");
    assert.doesNotMatch(code, /executeCodeLocal|executeCodeEx|executeMethod/);
  });

  // Cheat Engine's Mono/IL2CPP helper cannot be injected under FEX (1.0.5). Which entries need
  // it is in backend/test_table_scan.py; here that the panel says so, only on ARM.
  test("on ARM the panel points out entries that need an injected helper", () => {
    const panel = read("src/views/TablePanel.tsx");
    assert.match(panel, /setArmRisk\(new Set\(result\.arm \? result\.injection \|\| \[\] : \[\]\)\)/);
    assert.match(panel, /armRisk\.has\(String\(entry\.id\)\) \? <div[^>]*>\{t\.panelArmMaybe\}/);
    assert.match(panel, /arm \? `\$\{t\.panelInjectionFailed\} · \$\{t\.panelArmMaybe\}`/);
  });

  // Cheat Engine silently refuses a signed table under Wine (1.0.4).
  test("a signed table is opened without its signature", () => {
    const table = path.join(temporary, "signed.ct");
    writeFileSync(table, "<CheatTable><A/><Signature>x\ny</Signature></CheatTable>");
    assert.equal(bridge(`ENV.GCM_TABLE = "${table}"; ENV.GCM_UNSIGN = "1"; start(); tick(); emit("loaded", LOADED)`).loaded,
      "<CheatTable><A/></CheatTable>");
  });

  // The plugin empties the command file when a session starts. Commands already run must
  // not run again, new ones must (1.0.5).
  test("commands run once each, also after the file was emptied", () => {
    const { opened } = bridge(`start(); tick(); send('"attach":7'); tick(); tick()
      os.remove(ENV.GCM_RUNTIME .. "/commands.jsonl"); send('"attach":8'); tick(); emit("opened", table.concat(OPENED, " "))`);
    assert.equal(opened, "7 8");
  });
});

// ---------------------------------------------------------------- Trainers under Wine

describe("Trainers under Wine", { skip: without("x86_64-w64-mingw32-gcc", "Xvfb", "wineserver"), timeout: 240_000 }, () => {
  const bin = path.join(temporary, "bin"), prefix = path.join(temporary, "prefix");
  const wine = process.env.WINE || (has("wine") ? "wine" : "/usr/lib/wine/wine64");
  const environment = { ...process.env, WINEPREFIX: prefix, WINEDEBUG: "-all", DISPLAY: ":97", LC_ALL: "C.UTF-8", WINEDLLOVERRIDES: "mscoree,mshtml=" };
  let screen, game;
  const run = (program, args = [], { env = {}, cwd = bin } = {}) => new Promise(resolve => execFile(program, args,
    { cwd, env: { ...environment, ...env }, encoding: "utf8", timeout: 90_000 }, (error, stdout) => resolve({ code: error?.code ?? 0, stdout })));
  const wait = seconds => new Promise(resolve => setTimeout(resolve, seconds * 1000));
  /** Starts the stand-in trainer through the starter in a folder of its own; reads back what both wrote. */
  async function start(name, { mode = "", seconds = 3, args = programs => [programs], env = {}, files = { "Trainer.exe": "probe.exe" } } = {}) {
    const folder = path.join(temporary, name);
    mkdirSync(folder, { recursive: true });
    for (const file of ["gcm-start.exe", "gcm-pipewait.dll", "gcm-ce-context.dll"]) cpSync(path.join(bin, file), path.join(folder, `.${file}`));
    for (const [file, source] of Object.entries(files)) cpSync(path.join(bin, source), path.join(folder, file));
    const windows = file => `Z:${path.join(folder, file).replaceAll("/", "\\")}`;
    // Only the starter is waited for: what it started may stay open, and would keep a pipe open.
    const code = await new Promise(resolve => spawn(wine, [path.join(folder, ".gcm-start.exe"), ...args(windows("Trainer.exe"), windows)],
      { cwd: folder, env: { ...environment, PROBE: mode, PROBE_OUT: windows("probe.txt"), ...env }, stdio: "ignore" }).on("exit", resolve));
    await wait(seconds);
    const text = file => { try { return readFileSync(path.join(folder, file), "utf8"); } catch { return ""; } };
    return { code, folder, windows, log: text(".gcm-launch.log"), said: text("probe.txt").split("\n"),
      events: text(".gcm-events.log").split("\n").filter(Boolean).map(line => { const [, , kind, , detail] = line.split("\t"); return `${kind} ${detail}`; }) };
  }
  const registry = (...args) => run(wine, ["reg", ...args]);
  const DRAWING = "HKCU\\Software\\Microsoft\\Avalon.Graphics";

  before(async () => {
    const gcc = (...args) => run("x86_64-w64-mingw32-gcc", ["-O1", "-municode", ...args], { cwd: ROOT });
    const plain = (...args) => run("x86_64-w64-mingw32-gcc", ["-O1", "-w", ...args], { cwd: ROOT });
    mkdirSync(bin);
    screen = spawn("Xvfb", [":97", "-screen", "0", "1280x800x24"], { stdio: "ignore" });
    const built = await Promise.all([
      run("bash", ["scripts/build_native.sh"], { cwd: ROOT, env: { OUT: bin } }),
      gcc("-o", `${bin}/probe.exe`, "tests/native/probe.c", "-ladvapi32"),
      gcc("-DHOLD", "-o", `${bin}/hold.exe`, "tests/native/probe.c", "-ladvapi32"),
      plain("-o", `${bin}/pipewait.exe`, "tests/native/pipewait.c"),
      plain("-o", `${bin}/machine.exe`, "tests/native/machine.c", "-lshell32"),
      plain("-DSTART", "-o", `${bin}/arm-start.exe`, "tests/native/machine.c", "-lshell32", "-ladvapi32"),
      plain("-o", `${bin}/context.exe`, "tests/native/ce_context.c"),
      plain("-Wl,--disable-dynamicbase", "-o", `${bin}/notice.exe`, "tests/native/notice.c"),
    ]);
    assert.deepEqual(built.map(item => item.code), built.map(() => 0));
    await run(wine, ["wineboot", "-i"]);
    // An ordinary process, as the game is. Without one Wine ends the trainers at once.
    game = spawn(wine, [`${bin}/probe.exe`], { env: { ...environment, PROBE: "play" }, stdio: "ignore" });
    await wait(1);
  });
  after(async () => {
    await run("wineserver", ["-k"]);
    screen?.kill();
  });

  // Each check of these programs is one fix; see the comments at the top of native/*.c.
  // Input checks: newer FLiNG trainers froze on Proton 11 after a switch to the game and
  // back (1.0.7). Module lists: 32-bit games (1.0.6). Pipe waits, code writes, code caves
  // and process rights: FEX on ARM (1.0.4). Machine: DroidDeck's Proton (1.0.7). Contexts:
  // the 64-bit Cheat Engine on ARM (1.0.5). Notice: on ARM, cheats that change a game's code
  // showed as on but did nothing, in trainers and in Cheat Engine (1.0.7).
  test("the library loaded into trainers, the ARM check and the Cheat Engine adapter work", async () => {
    for (const program of ["pipewait", "machine", "context", "notice"]) {
      const { code, stdout } = await run(wine, [`${bin}/${program}.exe`]);
      assert.ok(code === 0 && /\S/.test(stdout) && !/^not ok/m.test(stdout), `${program}: exit ${code}\n${stdout}`);
    }
  });

  // Zeroed memory: FLiNG's Resident Evil 2 trainer crashed with 0xc0000005 (1.0.7).
  // Software drawing: trainer windows stayed black in Game Mode (1.0.6). Stale records:
  // "Previous trainer instance did not exit properly" (1.0.6). The library: its own fixes.
  test("a trainer starts with zeroed memory, software drawing, no stale record and the library", async () => {
    const users = path.join(prefix, "drive_c/users");
    const home = readdirSync(users).find(name => name !== "Public");
    const record = path.join(users, home, "AppData/Local/FLiNGTrainer/trainer-logs/T/info.ini");
    mkdirSync(path.dirname(record), { recursive: true });
    writeFileSync(record, "[Game]\r\nPid=99999\r\nProcess=gone.exe\r\n");
    const { said, log } = await start("plain", { mode: "pipe", seconds: 5 });
    assert.ok(said.includes("WINE_HEAP_ZERO_MEMORY\t1"), said.join("\n"));
    assert.ok(said.includes("software drawing\t1"), said.join("\n"));
    assert.doesNotMatch(readFileSync(record, "utf8"), /99999/);
    assert.match(log, /waits longer for its pipes/);
    assert.ok(Number(said.find(line => line.startsWith("pipe wait"))?.split("\t")[1]) >= 150, said.join("\n"));
    // A player who chose otherwise keeps the choice.
    await registry("add", DRAWING, "/v", "DisableHWAcceleration", "/t", "REG_DWORD", "/d", "0", "/f");
    assert.ok((await start("chosen")).said.includes("software drawing\t0"));
  });

  // Under FEX on ARM the library for the pipe waits must be in the trainer before it runs.
  // Loaded 0.3 s later, while the trainer loads .NET, it left the trainer hanging without a
  // window, or ended it, in 5 of 46 starts; 100 of 100 went well this way (1.0.7).
  test("on ARM a trainer is prepared before it runs", async () => {
    const { said, log } = await start("arm", { mode: "pipe", seconds: 5, files: { "Trainer.exe": "probe.exe", ".gcm-start.exe": "arm-start.exe" } });
    assert.match(log, /waits longer for its pipes \(attempt 1, before it ran\)/);
    assert.ok(Number(said.find(line => line.startsWith("pipe wait"))?.split("\t")[1]) >= 150, said.join("\n"));
  });

  // About one start in a hundred under FEX, a program hangs while it loads its library: no
  // window, and the game could not be started again either (1.0.7). It is started anew; one
  // that always hangs is given up, and no copy of it stays behind.
  test("on ARM a program that hangs at loading is started anew", async () => {
    const files = { "Trainer.exe": "probe.exe", ".gcm-start.exe": "arm-start.exe" };
    const [once, always] = [await start("stuck", { mode: "stuck", seconds: 5, files }), await start("stuck-always", { mode: "stuck always", seconds: 1, files })];
    assert.equal(once.said.filter(line => line.startsWith("loads")).length, 2);
    assert.equal(once.code, 0);
    assert.ok(once.said.includes("started\tTrainer.exe"), once.said.join("\n"));
    assert.equal(always.code, 2);
    assert.equal(always.said.filter(line => line.startsWith("loads")).length, 3);
    assert.ok(always.events.some(event => event.startsWith("failed")), always.events.join("\n"));
    assert.notEqual(spawnSync("pgrep", ["-f", "stuck-always.Trainer.exe"]).status, 0);
  });

  // Steam shows the game as running until every ordinary Wine process has ended: the
  // trainer (1.0.2), what it hands over to, such as Cheat Engine's real program (1.0.7),
  // and the window of a console program (1.0.7).
  test("nothing a trainer starts keeps the game running in Steam", async () => {
    const { log, code } = await start("handoff", { mode: "handoff", seconds: 6 });
    assert.equal(code, 0);
    assert.match(log, /started .*Trainer\.exe as pid \d+ \(system process: yes\)/);
    assert.match(log, /handed over to Trainer\.exe \(pid \d+, system process: yes\)/);
    assert.match(log, /has a console window, pid \d+ \(system process: yes\)/);
  });

  // The panel tells what trainers did (1.0.5). A window shown before the starter listened
  // was missed, and the panel said "starting" for 30 seconds (1.0.7).
  test("a trainer's window, message box and exit code are reported", async () => {
    const [window, box] = await Promise.all([
      start("window", { mode: "window", seconds: 16 }), start("box", { mode: "box", seconds: 5 })]);
    assert.ok(window.events.some(item => /^window \d+ /.test(item)), window.events.join("\n"));
    assert.ok(window.events.some(item => item.startsWith("exit 0x00000005")), window.events.join("\n"));
    assert.ok(box.events.includes("dialog Error Message\\nAddress not found\\nTry again"), box.events.join("\n"));
  });

  // A program gone before the watcher looked for it was shown as "status unavailable" (1.0.7).
  test("the exit code of a program that ends at once is reported", async () => {
    // Who is first depends on the computer, so the handle that settles it is looked for as well.
    assert.match(read("native/gcm_start.c"), /DuplicateHandle\(GetCurrentProcess\(\), program, started\.hProcess, &kept/);
    for (const { events, log } of await Promise.all([1, 2, 3, 4].map(number => start(`quick${number}`, { seconds: 6 })))) {
      assert.ok(events.some(item => item.startsWith("exit 0x00000000")), `${events.join("\n")}\n${log}`);
      assert.ok(!events.some(item => item.startsWith("unwatched")), events.join("\n"));
    }
  });

  // The same fix, without the luck of who is first: the window is up before anyone looks.
  test("a window that was there before the starter looked is reported", async () => {
    const early = start("early", { mode: "window", seconds: 0 });
    const { folder, windows } = await early;
    await wait(2);
    const pid = /window of\t(\d+)/.exec(readFileSync(path.join(folder, "probe.txt"), "utf8"))[1];
    rmSync(path.join(folder, ".gcm-events.log"), { force: true });
    spawn(wine, [path.join(folder, ".gcm-start.exe"), "--watch", pid, windows("Trainer.exe")], { cwd: folder, env: environment, stdio: "ignore" });
    await wait(5);
    assert.match(readFileSync(path.join(folder, ".gcm-events.log"), "utf8"), /\twindow\t.*Probe window/);
  });

  // Beside a running game (1.0.7) the panel shows nothing about the trainer, by the
  // owner's decision; its message boxes are still needed to bring them forward. And a
  // running game must never be held: it would freeze.
  test("beside a running game only message boxes are reported, and the game is never held", async () => {
    const { events, log } = await start("beside", { mode: "box", seconds: 5, env: { GCM_GAME_RUNNING: "1" }, files: { "Trainer.exe": "hold.exe" } });
    assert.deepEqual(events, ["box Error Message\\nAddress not found\\nTry again"]);
    assert.doesNotMatch(log, /must start before the game/);
  });

  // Some trainers hook the game while it starts, so they have to be there first (1.0.5).
  test("the game waits for a trainer that must start before it", async () => {
    const folder = path.join(temporary, "hold");
    mkdirSync(folder);
    for (const name of ["steam.exe", "game.exe"]) cpSync(path.join(bin, "probe.exe"), path.join(folder, name));
    const steam = run(wine, [path.join(folder, "steam.exe")], { cwd: folder });
    await wait(1);
    const { log } = await start("hold", { mode: "window", seconds: 13, files: { "Trainer.exe": "hold.exe" } });
    assert.match(log, /held steam\.exe/);
    assert.match(log, /released 1 held processes after \d+ s \(trainer (ready|exited)\)/);
    await steam;
  });

  // Paths in another language than Windows' are lost in Cheat Engine's Lua. The 32-bit
  // build gets them from the environment (1.0.5), the bridge as an 8.3 name (1.0.7).
  test("Cheat Engine gets the table whole, whatever language its name is in", async () => {
    const files = { "Cheat Engine.exe": "probe.exe", "cheatengine-i386.exe": "probe.exe", "修改表 一.ct": "probe.exe" };
    const args = (_, windows) => ["--ce", windows("Cheat Engine.exe"), windows("修改表 一.ct")];
    const first = await start("ce 表", { files, args, env: { GCM_TABLE: `Z:${path.join(temporary, "ce 表", "修改表 一.ct").replaceAll("/", "\\")}` } });
    const table = first.windows("修改表 一.ct");
    assert.ok(first.said.includes(`argument\t${table}`), first.said.join("\n"));
    assert.match(first.said.find(line => line.startsWith("GCM_TABLE")), /^GCM_TABLE\t[\x20-\x7e]+$/);
    assert.ok(!first.said.some(line => line.startsWith("WINE_HEAP_ZERO_MEMORY")), "Cheat Engine starts as before");
    const second = await start("ce 表", { files, args: () => ["--ce-i386"],
      env: { GCM_CE_PATH: first.windows("Cheat Engine.exe"), GCM_CE_TABLE: table } });
    assert.ok(second.said.includes("started\tcheatengine-i386.exe"), second.said.join("\n"));
    assert.equal(second.said.filter(line => line === `argument\t${table}`).length, 2);
  });

  // Proton gives the game the same process ID on many starts. By that ID Cheat Engine found
  // the names of the session before and used their dead addresses: from the second start on,
  // the speed hack did nothing (1.0.7). Beside a running Cheat Engine the file is in use.
  test("Cheat Engine starts without the names of an earlier session", async () => {
    const users = path.join(prefix, "drive_c/users");
    const temp = path.join(users, readdirSync(users).find(name => name !== "Public"), "AppData/Local/Temp/Cheat Engine Symbols");
    mkdirSync(temp, { recursive: true });
    const names = path.join(temp, "cesymbols.xml");
    const files = { "Cheat Engine.exe": "probe.exe", "table.ct": "probe.exe" };
    const args = (_, windows) => ["--ce", windows("Cheat Engine.exe"), windows("table.ct")];
    writeFileSync(names, "<symbolsync/>");
    const { log } = await start("names", { files, args });
    assert.match(log, /cleared the names Cheat Engine kept/);
    assert.throws(() => readFileSync(names));
    writeFileSync(names, "<symbolsync/>");
    cpSync(path.join(bin, "probe.exe"), path.join(bin, "cheatengine-x86_64.exe"));
    const other = spawn(wine, [`${bin}/cheatengine-x86_64.exe`], { env: { ...environment, PROBE: "play" }, stdio: "ignore" });
    await wait(1.5);
    await start("names", { files, args });
    assert.equal(readFileSync(names, "utf8"), "<symbolsync/>");
    spawnSync("pkill", ["-KILL", "-f", "bin.cheatengine-x86_64.exe"]);
    other.kill();
  });

  // The last one here, as it ends the "game". The trainer must not outlive it (1.0.2).
  test("a trainer closes with the game", async () => {
    const running = () => spawnSync("pgrep", ["-f", "closing.Trainer.exe"]).status === 0;
    await start("closing", { mode: "play", seconds: 2 });
    assert.ok(running());
    spawnSync("pkill", ["-KILL", "-f", "bin.probe.exe"]);
    for (let i = 0; i < 20 && running(); i++) await wait(0.5);
    assert.ok(!running());
  });
});

// ---------------------------------------------------------------- Made for ARM (DroidDeck, FEX)
//
//  Every change made for ARM, and what tests it. No CI machine is ARM: the tests give the
//  code an ARM system to believe in. Go through this list on a device too.
//
//  Longer pipe waits, code writes, code caves, process rights . native/pipewait.c (1.0.4)
//  Input checks after a switch, 32-bit games' module lists .... native/pipewait.c (1.0.7)
//  Changed code counts in the game: trainers, Cheat Engine .... native/notice.c, pipewait.c, ce_context.c (1.0.7)
//  The search for a code cave is silent, or the game freezes .. native/pipewait.c (1.0.7)
//  Cheat Engine finds Windows functions: speed, Mono, C code .. native/ce_context.c (1.0.7)
//  Timers of Cheat Engine's Mono script: a freeze ............. "a timer made in another thread" (1.0.7)
//  7z and RAR where the system cannot unpack them ............. backend/test_archive.py (1.0.7)
//  The library is in the trainer before it runs ............... "on ARM a trainer is prepared" (1.0.7)
//  A program that hangs at loading is started anew ............ "hangs at loading" (1.0.7)
//  ARM is recognized although the system says x64 ............. native/machine.c (1.0.7)
//  The loading thread is not counted: internal errors ........ native/pipewait.c, ce_context.c (1.0.7)
//  Cheat Engine's context adapter ............................. native/ce_context.c, backend/test_launcher.py (1.0.5)
//  Paths reach Cheat Engine whole; no code runs inside it ..... "Cheat Engine gets the table whole", "runs no code inside" (1.0.5)
//  Entries that need an injected helper are pointed out ....... "on ARM the panel points out", backend/test_table_scan.py (1.0.5)
//  A library in a folder Wine cannot list (Android storage) ... backend/test_launcher.py, "a library without an ASCII path" (1.0.6)
//  Zeroed memory for trainers ................................. "a trainer starts with zeroed memory" (1.0.7)
//  Decky 3: the entry in the game menu ........................ "found on Decky 3 too" (1.0.7)
//  Starting beside a game without a container, ARM reaper ..... backend/test_running_start.py (1.0.7)
//  Protons that start no trainers, names with a suffix ........ "a Proton that cannot start trainers" (1.0.7)
//  File pickers outside /home ................................. "file pickers open where" (1.0.7)
//
// ---------------------------------------------------------------- Tested elsewhere
//
//  The game menu entry on every Steam version, Game Glance ... frontend/menu*.test.mjs
//  Launch options are never damaged; paths, quotes, /var/home  frontend/launch-options.test.mjs
//  Launcher script: odd paths, Android storage, uninstalled .. backend/test_launcher.py
//  Attaching to the right process, sessions .................. backend/test_table.py
//  Which window is the game, a trainer or a message box ...... backend/test_game_window.py
//  A trainer bigger than the game is not taken for it, nor
//  what a started .bat opens ................................. backend/test_running_start.py
//  Starting a trainer inside a running game's container, and
//  on Android, which has none ................................ backend/test_running_start.py
//  The library's move to ~/DeckyGCM, trash, local files ...... backend/test_library*.py, test_cache.py
//  Which Proton logs are deleted after a day ................. backend/test_proton_log.py
//  Downloads: cancel, retry, damaged archives, solid RAR ..... backend/test_downloads.py, test_archive.py
//
// ---------------------------------------------------------------- Only on a real device
//
//  Go through these before a release, in Game Mode:
//  - Proton 11, Elden Ring's FLiNG trainer: switch to the game and back ten times; it still reacts.
//  - Start a trainer while a game runs; it comes to the front and closes with the game.
//  - Quit a game with a trainer, and one with a table: Steam shows it as ended within seconds.
//  - Type 12x as a table value; "not a valid value" shows and the table still works.
//  - Move through the trainer page, search and Quick Access with a controller only.
//  - The DeckyGCM entry in the library menu and in the gear menu, with Game Glance on and off.
//  - ARM (DroidDeck, Decky 3): the DeckyGCM menu entry; a FLiNG trainer started with the game and one
//    started while it runs, both must show the game's process ID; a table. Then cheats must WORK,
//    not only show as on: a trainer's and a table's, one that changes code (no damage) and one
//    that changes a value (money), in a 64-bit and a 32-bit game. See tests/device/README.md.
