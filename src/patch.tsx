/**
 * Library context-menu patch that adds the "DeckyGCM" menu item and opens its route.
 */

import {
  afterPatch, type Export, fakeRenderComponent, findInReactTree, findInTree, findModuleByExport, findVar, MenuItem, Navigation, type Patch,
} from "@decky/ui";
import type { FC } from "react";

import { logFrontend } from "./utils/backend";
import { menuItemLabel } from "./utils/i18n";
import { gamePageRoute } from "./utils/routes";
import { GameGlanceMenuIcon } from "./views/GameGlanceMenuIcon";
import { PluginIcon } from "./views/icons";

const MENU_ITEM_KEY = "game-cheats-manager";
const APP_PROPERTIES_ITEM = "AppProperties";
// Game Glance redraws Steam's game menu from its items and gives each a key of its own, so
// the entry's action carries this mark: the copy Game Glance drew is found as well.
const MENU_ITEM_MARK = "__gcmMenuEntry";
const isOwnItem = (item: any) => item?.key === MENU_ITEM_KEY || item?.props?.onSelected?.[MENU_ITEM_MARK] === true;

const hasOnSelected = (item: any, marker: string) => {
  const onSelected = item?.onSelected ?? item?.props?.onSelected;
  return typeof onSelected === "function" && onSelected.toString().includes(marker);
};

const containsMenuItem = (item: any, marker: string) =>
  !!findInReactTree(item, (x) => hasOnSelected(x, marker));

const asMenuItems = (items: any): any[] | undefined => {
  if (Array.isArray(items)) return items;
  if (!items || typeof items !== "object") return undefined;
  return findInReactTree(
    items,
    (node) => Array.isArray(node) && node.some((item) => containsMenuItem(item, APP_PROPERTIES_ITEM)),
  );
};

// Always add before "Properties..."
const spliceMenuItem = (children: any, appid: number) => {
  const menuItems = asMenuItems(children);
  if (!menuItems) return;
  const propertiesMenuItemIdx = menuItems.findIndex((item) => containsMenuItem(item, APP_PROPERTIES_ITEM));
  if (propertiesMenuItemIdx < 0) return;
  const propertiesMenuItem = menuItems[propertiesMenuItemIdx];
  handleItemDupes(menuItems);
  menuItems.splice(
    menuItems.indexOf(propertiesMenuItem),
    0,
    <MenuItem
      key={MENU_ITEM_KEY}
      onSelected={Object.assign(() => {
        Navigation.Navigate(gamePageRoute(appid));
      }, { [MENU_ITEM_MARK]: true })}
    >
      <GameGlanceMenuIcon><PluginIcon /></GameGlanceMenuIcon>
      {menuItemLabel()}
    </MenuItem>,
  );
};

// Steam's game menu is recognized by its Properties entry, which both the library
// context menu and the game page's gear menu render. The gear menu (also opened by
// Game Glance) has no launch entry, so the launch entry cannot be used. Submenus
// such as Manage, screenshots and other menus have no Properties entry.
const isOpeningAppContextMenu = (items: any) => {
  const menuItems = asMenuItems(items);
  return !!menuItems?.some((item) => containsMenuItem(item, APP_PROPERTIES_ITEM));
};

const handleItemDupes = (items: any) => {
  const menuItems = asMenuItems(items);
  if (!menuItems) return;
  for (let i = menuItems.length - 1; i >= 0; i--) {
    if (isOwnItem(menuItems[i])) menuItems.splice(i, 1);
  }
};

const patchMenuItems = (menuItems: any, appid: number) => {
  const items = asMenuItems(menuItems);
  if (!items) return;
  let updatedAppid: number = appid;
  // find the first menu component that has the correct appid, sometimes the one passed is cached from another context menu
  const parentOverview = items.find(
    (x: any) => x?._owner?.pendingProps?.overview?.appid && x._owner.pendingProps.overview.appid !== appid,
  );
  if (parentOverview) {
    updatedAppid = parentOverview._owner.pendingProps.overview.appid;
  }
  if (updatedAppid === appid) {
    const foundApp = findInTree(items, (x) => x?.app?.appid, { walkable: ["props", "children"] });
    if (foundApp) {
      updatedAppid = foundApp.app.appid;
    }
  }
  spliceMenuItem(items, updatedAppid);
};

/**
 * Decky 3 has no findVar, and DroidDeck runs no later one. The Steam clients it
 * supports export the menu's factory from a module that names its class.
 */
const findExportedMenu = () => {
  const module = findModuleByExport((e: Export) => e?.toString?.().includes("().LibraryContextMenu"));
  const factory = Object.values(module || {}).find((sibling) => sibling?.toString().includes("navigator:"));
  return factory && fakeRenderComponent(factory as FC)?.type;
};

/** The game context menu is the class with these methods, wherever Steam keeps it. */
const findLibraryContextMenu = () =>
  typeof findVar !== "function" ? findExportedMenu() : findVar(
    (variable) =>
      variable?.prototype?.AddToNewCollection && variable.prototype.AddToFavorites && variable.prototype.BuildManageSubmenu,
  );

/** Install lazily: a Steam menu change must not prevent the sidebar loading. */
export default function installGameMenu(): () => void {
  const patches: Patch[] = [];
  const prototypes = new WeakSet<object>();
  const components = new WeakSet<object>();
  let currentAppId = 0;
  const cleanup = () => {
    for (const patch of patches.splice(0).reverse()) {
      try {
        patch.unpatch();
      } catch (error) {
        logFrontend("warning", "Failed to remove a library context menu patch", error);
      }
    }
  };
  // A failing handler only skips this menu; Steam still gets its own result.
  const hook = (target: any, key: string, handler: (args: any[], result: any) => void) => {
    patches.push(afterPatch(target, key, (args: any[], result: any) => {
      try {
        handler(args, result);
      } catch (error) {
        logFrontend("warning", "Skipping an incompatible library context menu", error);
      }
      return result;
    }));
  };
  const update = (items: any, appid: number) => {
    if (!appid || !isOpeningAppContextMenu(items)) return;
    handleItemDupes(items);
    patchMenuItems(items, appid);
  };
  try {
    const LibraryContextMenu = findLibraryContextMenu();
    if (typeof LibraryContextMenu?.prototype?.render !== "function") {
      logFrontend("warning", "Library context menu not found; the game menu entry is unavailable");
      return cleanup;
    }
    hook(LibraryContextMenu.prototype, "render", (_, component) => {
      const overviewId = component?._owner?.pendingProps?.overview?.appid;
      const found = findInTree(component?.props?.children, (x) => x?.app?.appid, { walkable: ["props", "children"] });
      const appid = overviewId ?? found?.app?.appid;
      if (!appid) return;
      currentAppId = appid;
      if (!components.has(component) && typeof component.type === "function") {
        components.add(component);
        hook(component, "type", (_, ret) => {
          const proto = ret?.type?.prototype;
          if (typeof proto?.render !== "function" || prototypes.has(proto)) return;
          prototypes.add(proto);
          hook(proto, "render", (_, rendered) => update(rendered?.props?.children?.[0], currentAppId));
          if (typeof proto.shouldComponentUpdate === "function") {
            hook(proto, "shouldComponentUpdate", ([next], result) => {
              if (result === true) update(next?.children, currentAppId);
            });
          }
        });
      }
      update(component?.props?.children, appid);
    });
  } catch (error) {
    logFrontend("error", "Library context menu patch failed", error);
    cleanup();
  }
  return cleanup;
}
