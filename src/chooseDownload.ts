import { toaster } from "@decky/api";
import { launchableFiles } from "./domain/trainer";
import { isTable } from "./domain/trainerCommand";
import { downloadEnd, usedDownloads } from "./hooks/useDownloads";
import { selectOutsidePage } from "./hooks/useTrainerLaunch";
import { getLibrary, logFrontend } from "./utils/backend";
import { errorMessage, PLUGIN_NAME, translations } from "./utils/i18n";

// The games whose trainer page is open: it uses their finished downloads itself (Modifiers).
const open = new Map<string, number>();

/** Notes that a game's trainer page is open; returns the function that ends it. */
export function gamePageOpened(appId: string): () => void {
  open.set(appId, (open.get(appId) ?? 0) + 1);
  return () => {
    const left = (open.get(appId) ?? 1) - 1;
    if (left > 0) open.set(appId, left); else open.delete(appId);
  };
}

/**
 * Uses a trainer downloaded for a game when its page was left before the
 * download ended. A table, which may have to be confirmed, and a trainer with
 * several programs wait until the page is opened again. A download that failed
 * by then is reported.
 */
export async function chooseWhenDone(id: string, appId: string, gameName: string) {
  try {
    const job = await downloadEnd(id);
    if (!job || open.has(appId)) return;
    if (job.state === "error") {
      toaster.toast({ title: translations().downloadFailed(job.trainer_name), body: errorMessage(job.error) });
      return;
    }
    const library = await getLibrary(appId, gameName);
    const trainer = library.trainers?.find(item => item.path === job.path);
    const programs = trainer ? launchableFiles(trainer) : [];
    if (!trainer || programs.length !== 1 || isTable(programs[0]) || open.has(appId) || usedDownloads.has(id)) return;
    usedDownloads.add(id);
    try { await selectOutsidePage(appId, library, trainer, programs[0]); }
    catch (error) {
      usedDownloads.delete(id); // The page tries again and shows why it fails.
      throw error;
    }
    toaster.toast({ title: PLUGIN_NAME, body: translations().downloadChosen(trainer.name) });
  } catch (error) {
    logFrontend("error", `Using the downloaded trainer for app ${appId} failed`, error);
  }
}
