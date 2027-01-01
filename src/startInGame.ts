import { useSyncExternalStore } from "react";
import { isCompatToolUnsupported } from "./domain/compatTool";
import { readLaunchDetails } from "./domain/steam";
import { programFiles } from "./domain/trainer";
import { followStartedBeside } from "./launchCheck";
import { downloadEnd, trackDownload, usedDownloads } from "./hooks/useDownloads";
import {
  type DownloadJob, downloadTrainer, getLibrary, type LocalTrainer, logFrontend, startCheatEngineInGame, startInGame, type TrainerResult,
  trainerExecutable,
} from "./utils/backend";

/** The running game a program starts beside. */
export interface Game { appId: string; name: string }
interface State {
  appId: string; starting: boolean; error: string;
  /** The row of the panel the failed start belongs to (rowOf, or a search result's ID). */
  row?: string;
}

// Kept outside the panel: it is unmounted when the menu closes, while a download it began goes on.
let state: State = { appId: "", starting: false, error: "" };
const listeners = new Set<() => void>();
function publish(next: State) {
  state = next;
  listeners.forEach(listener => listener());
}
const reason = (error: unknown) => error instanceof Error ? error.message : "unknownError";

/** Runs one start and keeps why it failed, for the panel. */
async function run(appId: string, start: () => Promise<void>, row = "") {
  publish({ appId, starting: true, error: "" });
  let error = "";
  try { await start(); }
  catch (cause) { error = reason(cause); }
  publish({ appId, starting: false, error, row });
}

/** Checks the answer to a start and follows what was started. */
async function started(appId: string, path: string, result: { success: boolean; error?: string }) {
  if (!result.success) {
    // Such a Proton hides the game from the backend, which then says there is none.
    const unsupported = result.error === "gameNotReady"
      && await readLaunchDetails(appId).then(details => isCompatToolUnsupported(details.compatTool), () => false);
    throw new Error(unsupported ? "protonUnsupported" : result.error || "startFailed");
  }
  void followStartedBeside(appId, path).catch(error => logFrontend("warning", `Following "${path}" beside app ${appId} failed`, error));
}

const startProgram = async (appId: string, path: string) => started(appId, path, await startInGame(appId, path));

/** Opens Cheat Engine without a table; the backend points it at the game. */
export const startCheatEngine = (appId: string) => run(appId, async () => {
  const result = await startCheatEngineInGame(appId);
  await started(appId, result.path || "", result);
});

/** Starts a program the player picked. The launch options stay as they are. */
export const startFile = (appId: string, path: string) => run(appId, () => startProgram(appId, path));

/** One program of a downloaded trainer, as the panel lists it. */
export const rowOf = (trainer: LocalTrainer, filename: string) => `${trainer.id}:${filename}`;

export const startTrainer = (appId: string, directory: string, trainer: LocalTrainer, filename: string) =>
  run(appId, async () => startProgram(appId, await trainerExecutable({ appId, directory, entryId: trainer.id, filename })), rowOf(trainer, filename));

/** Downloads a trainer into the game's folder and starts it once it is there. */
export async function downloadAndStart(game: Game, directory: string, trainer: TrainerResult) {
  publish({ appId: game.appId, starting: false, error: "" });
  try {
    const response = await downloadTrainer(trainer.id, game.appId, directory, trainer.version, game.name);
    if (!response.success || !response.job) throw new Error(response.error || "unknownError");
    // Started here once, not chosen for every start of the game (Modifiers).
    usedDownloads.add(response.job.id);
    trackDownload(response.job);
    void startWhenDone(game, response.job, trainer.id);
  } catch (error) { publish({ appId: game.appId, starting: false, error: reason(error), row: trainer.id }); }
}

async function startWhenDone(game: Game, begun: DownloadJob, row: string) {
  try {
    const job = await downloadEnd(begun.id);
    if (!job) return;
    if (job.state === "error") throw new Error(job.error || "unknownError");
    const library = await getLibrary(game.appId, game.name);
    const trainer = library.trainers?.find(item => item.path === job.path);
    const programs = trainer ? programFiles(trainer) : [];
    // One with several programs is in the panel's list of downloaded trainers, to choose from.
    if (trainer && programs.length === 1) await startTrainer(game.appId, library.directory || "", trainer, programs[0]);
    else if (!programs.length) throw new Error("executableRequired");
  } catch (error) {
    logFrontend("error", `Starting the downloaded trainer beside app ${game.appId} failed`, error);
    publish({ appId: game.appId, starting: false, error: reason(error), row });
  }
}

const subscribe = (listener: () => void) => {
  listeners.add(listener);
  return () => { listeners.delete(listener); };
};

/** Whether something is starting beside the game, and why the last start failed. */
export function useStartInGame(appId: string): Pick<State, "starting" | "error" | "row"> {
  const current = useSyncExternalStore(subscribe, () => state);
  return current.appId === appId ? current : { starting: false, error: "" };
}
