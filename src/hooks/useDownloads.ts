import timing from "../data/timing.json";
import { useSyncExternalStore } from "react";
import { DownloadJob, getDownloads } from "../utils/backend";
import { invalidateCheatEngine } from "./useCheatEngine";
import { invalidateLibrary } from "./useLibrary";

let jobs: DownloadJob[] = [];
let timer: number | undefined;
let generation = 0;
let request = 0;
let completed = "";
// Finished tasks the user closed. The backend keeps them until the plugin reloads.
const dismissed = new Set<string>();
/** Finished downloads that were used already: chosen on the game's page, or started beside the running game. */
export const usedDownloads = new Set<string>();
const listeners = new Set<() => void>();
const publish = (next: DownloadJob[]) => {
  jobs = next.filter((job) => !dismissed.has(job.id));
  listeners.forEach((listener) => listener());
};

async function poll(epoch: number) {
  const id = ++request;
  try {
    const next = await getDownloads();
    if (epoch !== generation || id !== request) return;
    publish(next);
    const signature = next.filter((job) => job.state === "done").map((job) => job.id).sort().join(",");
    if (signature !== completed) {
      completed = signature;
      invalidateLibrary();
      invalidateCheatEngine();
    }
  } catch {
    // Temporary RPC errors do not stop synchronization.
  } finally {
    if (epoch === generation && listeners.size) timer = window.setTimeout(() => { void poll(epoch); }, timing.downloads_poll_ms);
  }
}

function subscribe(listener: () => void) {
  listeners.add(listener);
  if (listeners.size === 1) void poll(++generation);
  return () => {
    listeners.delete(listener);
    if (!listeners.size) { generation++; window.clearTimeout(timer); }
  };
}

export function trackDownload(job: DownloadJob) {
  request++; // Discard a poll response started before this action.
  publish([...jobs.filter((item) => item.id !== job.id), job]);
}

/** The download once it is done or failed; undefined when it was cancelled or the backend no longer knows it. */
export async function downloadEnd(id: string): Promise<DownloadJob | undefined> {
  for (;;) {
    // A backend that does not answer is asked again.
    const known = await getDownloads().catch(() => undefined);
    const job = known?.find(item => item.id === id);
    if (known && (!job || job.state === "cancelled")) return undefined;
    if (job?.state === "done" || job?.state === "error") return job;
    await new Promise(resolve => window.setTimeout(resolve, timing.downloads_poll_ms));
  }
}

/** Hides a failed task's row for the rest of this frontend load. */
export function dismissDownload(id: string) {
  dismissed.add(id);
  publish(jobs);
}

export const useDownloads =() => useSyncExternalStore(subscribe, () => jobs);
