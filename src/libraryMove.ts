import { toaster } from "@decky/api";
import { readLaunchOptions, writeLaunchOptions } from "./domain/steam";
import { followLibrary } from "./domain/trainerCommand";
import { finishLibraryMove, getLauncher, locateTrainers, logFrontend, moveLibrary } from "./utils/backend";
import { PLUGIN_NAME, initLanguage, translations } from "./utils/i18n";

// Steam's EAppType values that can start a trainer: game, software, demo, beta, non-Steam shortcut.
const APP_TYPES = [1, 2, 8, 0x10000, 0x40000000];
const LIBRARY_POLL_MS = 2000;
// Games read at the same time, so a large library is read quickly without flooding Steam.
const READERS = 8;

type Collection = { allApps?: { appid: number; app_type: number }[] } | undefined;

/** Every game and shortcut of the signed-in account; empty until Steam has loaded them. */
function allGames(): string[] {
  const store = (window as unknown as { collectionStore?: { allGamesCollection?: Collection; allAppsCollection?: Collection } }).collectionStore;
  if (!store?.allGamesCollection?.allApps?.length && !store?.allAppsCollection?.allApps?.length) return [];
  const apps = [...store.allGamesCollection?.allApps ?? [], ...store.allAppsCollection?.allApps ?? []];
  return [...new Set(apps.filter(app => APP_TYPES.includes(app.app_type)).map(app => String(app.appid)))];
}

/**
 * Earlier versions let the user choose the trainer folder. The backend copies
 * such a library back to the one folder; this then rewrites the launch options
 * of every game that starts something from the old place. Runs at each start
 * until the backend finds nothing left that names it.
 */
export default function bringLibraryBack(): () => void {
  let stopped = false;
  const run = async () => {
    const move = await moveLibrary();
    if (!move.pending || stopped) return;
    await initLanguage();
    if (!move.ready) {
      if (move.error) toaster.toast({ title: PLUGIN_NAME, body: translations().libraryMoveFailed });
      return;
    }
    let games = allGames();
    while (!games.length && !stopped) {
      await new Promise(resolve => window.setTimeout(resolve, LIBRARY_POLL_MS));
      games = allGames();
    }
    const launcher = await getLauncher();
    let updated = 0, failed = 0;
    const read = async () => {
      for (let appId = games.pop(); appId !== undefined && !stopped; appId = games.pop()) {
        try {
          const options = await readLaunchOptions(appId);
          const next = await followLibrary(options, launcher, locateTrainers);
          if (next === undefined) continue;
          await writeLaunchOptions(appId, options, () => next);
          logFrontend("info", `Launch options of app ${appId} now name the trainers in the library`);
          updated++;
        } catch (error) {
          failed++;
          logFrontend("warning", `Moving the launch options of app ${appId} failed`, error);
        }
      }
    };
    await Promise.all(Array.from({ length: READERS }, read));
    if (stopped) return;
    logFrontend("info", `Library move: ${updated} launch options updated, ${failed} failed`);
    if (updated) toaster.toast({ title: PLUGIN_NAME, body: translations().libraryMoved(updated) });
    await finishLibraryMove();
  };
  void run().catch(error => logFrontend("error", "Bringing the trainer library back failed", error));
  return () => { stopped = true; };
}
