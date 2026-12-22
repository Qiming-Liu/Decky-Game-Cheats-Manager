import timing from "./data/timing.json";
import { useSyncExternalStore } from "react";
import { programFiles } from "./domain/trainer";
import { trackDownload, usedDownloads } from "./hooks/useDownloads";
import {
  type DownloadJob, downloadTrainer, getDownloads, getLibrary, type LocalTrainer, logFrontend, startInGame, type TrainerResult, trainerExecutable,
} from "./utils/backend";

/** The running game a program starts beside. */
export interface Game { appId: string; name: string }
interface State { appId: string; starting: boolean; error: string }

// Kept outside the panel: it is unmounted when the menu closes, while a download it began goes on.
let state: State = { appId: "", starting: false, error: "" };
const listeners = new Set<() => void>();
function publish(next: State) {
  state = next;
  listeners.forEach(listener => listener());
}
const reason = (error: unknown) => error instanceof Error ? error.message : "unknownError";

/** Runs one start and keeps why it failed, for the panel. */
async function run(appId: string, start: () => Promise<void>) {
  publish({ appId, starting: true, error: "" });
  let error = "";
  try { await start(); }
  catch (cause) { error = reason(cause); }
  publish({ appId, starting: false, error });
}

async function startProgram(appId: string, path: string) {
  const result = await startInGame(appId, path);
  if (!result.success) throw new Error(result.error || "startFailed");
}

/** Starts a program the player picked. The launch options stay as they are. */
export const startFile = (appId: string, path: string) => run(appId, () => startProgram(appId, path));

export const startTrainer = (appId: string, directory: string, trainer: LocalTrainer, filename: string) =>
  run(appId, async () => startProgram(appId, await trainerExecutable({ appId, directory, entryId: trainer.id, filename })));

/** Downloads a trainer into the game's folder and starts it once it is there. */
export async function downloadAndStart(game: Game, directory: string, trainer: TrainerResult) {
  publish({ appId: game.appId, starting: false, error: "" });
  try {
    const response = await downloadTrainer(trainer.id, game.appId, directory, trainer.version, game.name);
    if (!response.success || !response.job) throw new Error(response.error || "unknownError");
    // Started here once, not chosen for every start of the game (Modifiers).
    usedDownloads.add(response.job.id);
    trackDownload(response.job);
    void startWhenDone(game, response.job);
  } catch (error) { publish({ appId: game.appId, starting: false, error: reason(error) }); }
}

async function finished(id: string): Promise<DownloadJob | undefined> {
  for (;;) {
    // A backend that does not answer is asked again; one that no longer knows the job ends the wait.
    const jobs = await getDownloads().catch(() => undefined);
    const job = jobs?.find(item => item.id === id);
    if (jobs && (!job || job.state === "cancelled")) return undefined;
    if (job?.state === "done" || job?.state === "error") return job;
    await new Promise(resolve => window.setTimeout(resolve, timing.downloads_poll_ms));
  }
}

async function startWhenDone(game: Game, begun: DownloadJob) {
  try {
    const job = await finished(begun.id);
    if (!job) return;
    if (job.state === "error") throw new Error(job.error || "unknownError");
    const library = await getLibrary(game.appId, game.name);
    const trainer = library.trainers?.find(item => item.path === job.path);
    const programs = trainer ? programFiles(trainer) : [];
    // One with several programs is listed in the panel, to choose from.
    if (trainer && programs.length === 1) await startTrainer(game.appId, library.directory || "", trainer, programs[0]);
    else if (!programs.length) throw new Error("executableRequired");
  } catch (error) {
    logFrontend("error", `Starting the downloaded trainer beside app ${game.appId} failed`, error);
    publish({ appId: game.appId, starting: false, error: reason(error) });
  }
}

const subscribe = (listener: () => void) => {
  listeners.add(listener);
  return () => { listeners.delete(listener); };
};

/** Whether something is starting beside the game, and why the last start failed. */
export function useStartInGame(appId: string): Pick<State, "starting" | "error"> {
  const current = useSyncExternalStore(subscribe, () => state);
  return current.appId === appId ? current : { starting: false, error: "" };
}
