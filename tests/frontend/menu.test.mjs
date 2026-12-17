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

test("every nested Steam patch is removed, even after repeated renders", () => {
  class Inner {
    render() { return { props: { children: [[]] } }; }
    shouldComponentUpdate() { return true; }
  }
  const component = { _owner: { pendingProps: { overview: { appid: 123 } } }, props: { children: [] }, type: () => ({ type: Inner }) };
  class Library { render() { return component; } }
  const originals = [Library.prototype.render, component.type, Inner.prototype.render, Inner.prototype.shouldComponentUpdate];
  let count = 0;
  const install = loadMenu({
    findModuleByExport: () => ({ factory: function () { /* navigator: */ } }),
    fakeRenderComponent: () => ({ type: Library }), findInTree: () => null,
    afterPatch(target, key, callback) {
      const original = target[key];
      target[key] = function (...args) { return callback(args, original.apply(this, args)); };
      count++;
      return { unpatch() { target[key] = original; count--; } };
    },
  });
  const cleanup = install();
  new Library().render();
  component.type(); component.type();
  assert.equal(count, 4);
  cleanup(); cleanup();
  assert.equal(count, 0);
  assert.deepEqual([Library.prototype.render, component.type, Inner.prototype.render, Inner.prototype.shouldComponentUpdate], originals);
});

test("missing Steam menu leaves plugin initialization available", () => {
  const install = loadMenu({ findModuleByExport() { throw new Error("Steam changed"); } });
  assert.doesNotThrow(() => install()());
});

class ScopedMenu { render() {} GetTargetApps() {} BuildManageSubmenu() {} }

/** Installs the menu patch and returns the prototypes that got a render patch. */
function installWith(ui) {
  const patched = [];
  const logs = [];
  const install = loadMenu({
    findModuleByExport: () => undefined,
    afterPatch(target, key) {
      patched.push(target);
      return { unpatch() { patched.splice(patched.indexOf(target), 1); } };
    },
    ...ui,
  }, logs);
  return { cleanup: install(), patched, logs };
}

test("ES-module Steam clients: the menu class is found in Decky's module scopes", () => {
  class Other { render() {} }
  const unreadable = { get broken() { throw new ReferenceError("not initialized"); } };
  const { cleanup, patched } = installWith({
    moduleScopes: new Map([["library.js", { a: Other, b: 1 }], ["bad.js", unreadable], ["chunk.js", { c: null, d: ScopedMenu }]]),
  });
  assert.deepEqual(patched, [ScopedMenu.prototype]);
  cleanup();
  assert.deepEqual(patched, []);
});

test("a failing webpack lookup falls back to the module scopes", () => {
  const { patched } = installWith({
    findModuleByExport() { throw new Error("Steam changed"); },
    moduleScopes: new Map([["chunk.js", { d: ScopedMenu }]]),
  });
  assert.deepEqual(patched, [ScopedMenu.prototype]);
});

test("the webpack menu is used when both lookups find one", () => {
  class WebpackMenu { render() {} }
  const { patched } = installWith({
    findModuleByExport: () => ({ factory: function () { /* navigator: */ } }),
    fakeRenderComponent: () => ({ type: WebpackMenu }),
    moduleScopes: new Map([["chunk.js", { d: ScopedMenu }]]),
  });
  assert.deepEqual(patched, [WebpackMenu.prototype]);
});

test("a subclass of the menu is not taken for the menu", () => {
  class Derived extends ScopedMenu {}
  const { patched, logs } = installWith({ moduleScopes: new Map([["chunk.js", { d: Derived }]]) });
  assert.deepEqual(patched, []);
  assert.deepEqual(logs, [["warning", "Library context menu not found; the game menu entry is unavailable"]]);
});
