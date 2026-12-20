import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";
import ts from "typescript";

function loadMenu(ui, logs = []) {
  const source = readFileSync(new URL("../../src/patch.tsx", import.meta.url), "utf8");
  const { outputText } = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.CommonJS, jsx: ts.JsxEmit.ReactJSX },
  });
  const module = { exports: {} };
  vm.runInNewContext(outputText, {
    module, exports: module.exports,
    require(name) {
      if (name === "@decky/ui") return ui;
      if (name === "react/jsx-runtime") return { jsx: () => ({}) };
      return { menuItemLabel: () => "GCM", gamePageRoute: (id) => `/gcm/${id}`, logFrontend: (level, message) => logs.push([level, message]) };
    },
  });
  return module.exports.default;
}

/** Decky's findVar: the first variable the filter accepts. */
const findVarIn = (...variables) => (filter) => variables.find((variable) => filter(variable));

const afterPatch = (counter = { count: 0 }) => (target, key, callback) => {
  const original = target[key];
  target[key] = function (...args) { return callback(args, original.apply(this, args)); };
  counter.count++;
  return { unpatch() { target[key] = original; counter.count--; } };
};

class LibraryMenu {
  render() { return undefined; }
  AddToNewCollection() {}
  AddToFavorites() {}
  BuildManageSubmenu() {}
}

test("the menu is the variable with the collection, favorite and manage methods", () => {
  class Other { render() {} AddToFavorites() {} }
  const patched = [];
  const install = loadMenu({
    findVar: findVarIn(undefined, 1, Other, LibraryMenu),
    afterPatch(target) { patched.push(target); return { unpatch() {} }; },
  });
  install();
  assert.deepEqual(patched, [LibraryMenu.prototype]);
});

test("every nested Steam patch is removed, even after repeated renders", () => {
  class Inner {
    render() { return { props: { children: [[]] } }; }
    shouldComponentUpdate() { return true; }
  }
  const component = { _owner: { pendingProps: { overview: { appid: 123 } } }, props: { children: [] }, type: () => ({ type: Inner }) };
  class Library extends LibraryMenu { render() { return component; } }
  const originals = [Library.prototype.render, component.type, Inner.prototype.render, Inner.prototype.shouldComponentUpdate];
  const counter = { count: 0 };
  const install = loadMenu({ findVar: findVarIn(Library), findInTree: () => null, findInReactTree: () => null, afterPatch: afterPatch(counter) });
  const cleanup = install();
  new Library().render();
  new Library().render();
  component.type(); component.type();
  assert.equal(counter.count, 4);
  cleanup(); cleanup();
  assert.equal(counter.count, 0);
  assert.deepEqual([Library.prototype.render, component.type, Inner.prototype.render, Inner.prototype.shouldComponentUpdate], originals);
});

test("a missing Steam menu leaves plugin initialization available", () => {
  const logs = [];
  const install = loadMenu({ findVar: () => undefined, afterPatch: afterPatch() }, logs);
  assert.doesNotThrow(() => install()());
  assert.deepEqual(logs, [["warning", "Library context menu not found; the game menu entry is unavailable"]]);
  assert.doesNotThrow(() => loadMenu({ findVar() { throw new Error("Steam changed"); } })()());
});

test("a menu the patch cannot read still renders as Steam built it", () => {
  const logs = [];
  const component = { get props() { throw new Error("new menu layout"); } };
  class Library extends LibraryMenu { render() { return component; } }
  const install = loadMenu({ findVar: findVarIn(Library), afterPatch: afterPatch() }, logs);
  install();
  assert.equal(new Library().render(), component);
  assert.deepEqual(logs, [["warning", "Skipping an incompatible library context menu"]]);
});

test("one patch that fails to come off does not keep the others on", () => {
  const logs = [];
  const install = loadMenu({
    findVar: findVarIn(LibraryMenu),
    afterPatch() { return { unpatch() { throw new Error("already gone"); } }; },
  }, logs);
  assert.doesNotThrow(() => install()());
  assert.deepEqual(logs, [["warning", "Failed to remove a library context menu patch"]]);
});
