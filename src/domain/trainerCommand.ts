import { LaunchOptions, LaunchOptionDefinition, renderWord } from "./options";
import { parseLiteralWord, parseRawWords } from "./parser";
import data from "../data/trainers.json";
import { isTableFile } from "./fileTypes";
import { folderOf } from "./paths";

const command = "PROTON_REMOTE_DEBUG_CMD";
const filesystem = "PRESSURE_VESSEL_FILESYSTEMS_RW";
export const TRAINER_NAMES: readonly string[] = [command, filesystem];
const environment = (name: string, value: string, raw?: string): LaunchOptionDefinition =>
  ({ kind: "environment", name, value, ...(raw === undefined ? {} : { raw }) });
// SteamOS-style systems reach the same home through /home and /var/home.
const canonical = (path: string) => path.startsWith("/var/home/") ? path.slice(4) : path;
const within = (path: string, folder: string) => canonical(path).startsWith(`${canonical(folder)}/`);
/** True when both name the same file, whichever way the home directory is written. */
export const samePath = (first: string, second: string) => canonical(first) === canonical(second);

/**
 * The command run beside the game. Steam runs launch options through a shell,
 * so a value written as `~/"..."` names a path in `home`, the user's home directory.
 */
export const trainerCommand = (source: string, home = "") => {
  const options = LaunchOptions.parse(source);
  const value = options.getEnvironment(command);
  if (value === undefined) {
    const written = options.getEnvironmentSource(command);
    const rest = written?.startsWith("~/") && home ? parseLiteralWord(written.slice(1)) : undefined;
    return rest === undefined ? undefined : home + rest;
  }
  // Earlier versions quoted the path a second time; read those values too.
  return /^'.*'$/.test(value) ? parseLiteralWord(value) ?? value : value;
};
const windowsPath = (path: string) => `Z:${path.split("/").join("\\")}`;
// Batch files expand %, so such paths cannot be passed; quotes end the
// argument, and backslashes would read as folder separators. The backend has
// the same rule (library_settings.passable).
const passable = (path: string) => path.startsWith("/") && !/[\x00-\x1f:%"\\]/.test(path);

// Wine quotes an argument only for a space in it; without quotes, cmd reads
// these as syntax. The launcher script takes the space in front off again.
const padded = (argument: string) =>
  argument.startsWith(" ") || (/[&,;=^|<>()@]/.test(argument) && !/\s/.test(argument)) ? ` ${argument}` : argument;

const CHEAT_ENGINE_FLAG = "--ce";
/** A Cheat Engine table, which the launcher opens through Cheat Engine. */
export const isTable = isTableFile;

/**
 * The command that starts `programs` in order through the launcher script.
 * Proton splits the value into words and runs them with Wine. The script lives
 * in the trainer library, so programs inside it are passed relative to the
 * script's folder; others as full Windows paths. Tables need `cheatEngine`,
 * the Cheat Engine program, which the launcher is told first.
 */
export function launcherCommand(script: string, programs: string[], cheatEngine = ""): string {
  if (!programs.length || !programs.every(passable)) throw new Error("Choose a valid absolute Linux program path without special characters.");
  const tables = programs.some(isTable);
  if (tables && !cheatEngine) throw new Error("cheat_engine_missing");
  if (tables && !passable(cheatEngine)) throw new Error("Choose a valid absolute Linux program path without special characters.");
  const root = folderOf(script);
  const argument = (program: string) => padded(within(program, root)
    ? canonical(program).slice(canonical(root).length + 1).split("/").join("\\") : windowsPath(program));
  const engine = tables ? [CHEAT_ENGINE_FLAG, argument(cheatEngine)] : [];
  return [script, ...engine, ...programs.map(argument)].map(renderWord).join(" ");
}

/** The launcher's arguments as Linux paths, when `command` runs one of `scripts`. */
function launcherArguments(command: string | undefined, scripts: string[]): { engine: string; programs: string[] } | undefined {
  const words = command ? parseRawWords(command)?.map(parseLiteralWord) : undefined;
  if (!words || words.some(word => word === undefined)) return undefined;
  const script = scripts.find(item => item && canonical(item) === canonical(words[0]!));
  if (!script) return undefined;
  const root = folderOf(script);
  const path = (argument: string) => {
    const word = argument.replace(/^ /, "");
    return /^Z:\\/i.test(word)
      ? word.slice(2).split("\\").join("/") : `${root}/${word.split("\\").join("/")}`;
  };
  const rest = words.slice(1) as string[];
  return rest[0] === CHEAT_ENGINE_FLAG
    ? { engine: rest[1] === undefined ? "" : path(rest[1]), programs: rest.slice(2).map(path) }
    : { engine: "", programs: rest.map(path) };
}

/**
 * The programs a command starts: the launcher's arguments, or one program
 * named directly. `scripts` are the launcher's current path first, then
 * earlier ones still recognized (they took full Windows paths only).
 */
export function launcherPrograms(command: string | undefined, ...scripts: string[]): string[] {
  if (!command) return [];
  const launched = launcherArguments(command, scripts);
  if (launched) return launched.programs;
  const words = parseRawWords(command)?.map(parseLiteralWord);
  return words?.length === 1 && words[0] !== undefined ? [words[0]] : [command];
}

/**
 * The programs whose processes a command leads to, to look for once the game runs. In a
 * command the plugin did not write, only the words that name a program or table count.
 */
export function startedPrograms(command: string | undefined, ...scripts: string[]): string[] {
  if (!command || launcherArguments(command, scripts)) return launcherPrograms(command, ...scripts);
  return (parseRawWords(command) ?? []).map(parseLiteralWord)
    .filter((word): word is string => word !== undefined && /\.(exe|bat|ct|cetrainer)$/i.test(word) && !/(^|[\\/])\.gcm\.bat$/.test(word));
}

/** True when `command` runs one of the launcher `scripts`. */
export const runsLauncher = (command: string | undefined, ...scripts: string[]): boolean =>
  launcherArguments(command, scripts) !== undefined;

/** The Cheat Engine program a launcher command names, if any. */
export const launcherCheatEngine = (command: string | undefined, ...scripts: string[]): string =>
  launcherArguments(command, scripts)?.engine ?? "";

/** The value written as `~/"..."` when it starts in the home directory. */
function homeWord(value: string, home: string): string | undefined {
  if (!home || !within(value, home)) return undefined;
  return `~/${renderWord(canonical(value).slice(canonical(home).length + 1))}`;
}

const inside = (folder: string, root: string) => {
  const prefix = root.endsWith("/") ? root : `${root}/`;
  return root.startsWith("/") && folder.startsWith(prefix);
};

/**
 * Roots the Steam Linux Runtime container already shares with every game
 * (home directories, removable media and common mount points), so folders
 * under them need no `PRESSURE_VESSEL_FILESYSTEMS_RW` entry. `/var/home` is
 * where SteamOS-style systems keep the real home directories.
 */
const SHARED_ROOTS: readonly string[] = data.container_shared_roots;
export const sharedByDefault = (folder: string) => SHARED_ROOTS.some(root => folder === root || inside(folder, root));

/**
 * Sets the command run beside the game, sharing `folders` (by default the
 * command's own folder) with the game when the container would not see them
 * anyway. No command removes it.
 *
 * The plugin's own entries are taken out first: folders the previous
 * command's programs and Cheat Engine needed, the launcher's folder, and folders inside the
 * trainer `libraries` (only trainers live there; pass the library both as
 * configured and resolved). Every other entry stays, and an empty variable
 * is removed. A path in the owner's `home` is written as `~/...`.
 */
export function setTrainerCommand(source: string, path?: string, folders?: string[],
  owner: { script?: string; scripts?: string[]; libraries?: string[]; home?: string } = {}): string {
  const options = LaunchOptions.parse(source);
  if (!options.editable) throw new Error("These launch options cannot be edited safely. Review them in Steam Properties.");
  if (options.hasEnvironment(filesystem) && options.getEnvironment(filesystem) === undefined)
    throw new Error("The shared-folder setting contains a dynamic value and cannot be edited safely.");
  const edits: Parameters<LaunchOptions["edit"]>[0][number][] = [
    { kind: "disable", definition: environment(command, "") },
  ];
  const shared = path ? folders ?? [folderOf(path)] : [];
  if (path) {
    if (/[\x00-\x1f]/.test(path) || !shared.every(folder => folder.startsWith("/") && !/[\x00-\x1f:]/.test(folder)))
      throw new Error("Choose a valid absolute Linux program path without special characters.");
    // A plain program path is shared through its folder, which cannot hold a colon.
    if (!folders && (!path.startsWith("/") || path.includes(":")))
      throw new Error("Choose a valid absolute Linux program path without special characters.");
  }
  const needed = shared.filter(folder => !sharedByDefault(folder));
  const scripts = [owner.script ?? "", ...owner.scripts ?? []];
  const before = trainerCommand(source, owner.home);
  const previous = [...launcherPrograms(before, ...scripts), launcherCheatEngine(before, ...scripts)]
    .filter(program => program.startsWith("/")).map(folderOf);
  for (const script of scripts) if (script) previous.push(folderOf(script));
  const ours = (folder: string) => !needed.includes(folder)
    && (previous.includes(folder) || (owner.libraries ?? []).some(library => inside(folder, library)));
  const existing = options.getEnvironment(filesystem);
  const directories = existing ? existing.split(":").filter(folder => folder && !ours(folder)) : [];
  for (const directory of needed) if (!directories.includes(directory)) directories.push(directory);
  if (existing !== undefined || directories.length) {
    if (directories.join(":") !== existing) edits.push(directories.length
      ? { kind: "enable", definition: environment(filesystem, directories.join(":")) }
      : { kind: "disable", definition: environment(filesystem, "") });
  }
  if (path) edits.push({ kind: "enable", definition: environment(command, path, homeWord(path, owner.home ?? "")) });
  const result = options.edit(edits);
  if (!result.ok) throw new Error("Could not update launch options safely.");
  return result.value.toString();
}

const protonLog = "PROTON_LOG";
/**
 * Proton takes this off its usual log channels: the one left out writes most of
 * the log, hundreds of megabytes within minutes in some games, and tells least.
 */
const protonLogValue = "-unwind";
/**
 * Proton's log beside the trainer command, for bug reports: `on` writes
 * PROTON_LOG=-unwind when the variable is not set yet, otherwise the value the
 * plugin wrote earlier (`owned`) is taken out again. A value someone else set
 * always stays. Returns the launch options and whether the plugin now owns it.
 */
export function setProtonLog(source: string, on: boolean, owned: boolean): { value: string; owned: boolean } {
  const options = LaunchOptions.parse(source);
  const current = options.getEnvironment(protonLog);
  // Earlier versions wrote 1.
  const ours = owned && (current === protonLogValue || current === "1");
  if (on && (ours ? current === protonLogValue : options.hasEnvironment(protonLog))) return { value: source, owned: ours };
  if (!on && !ours) return { value: source, owned: false };
  const result = options.edit([{ kind: on ? "enable" : "disable", definition: environment(protonLog, on ? protonLogValue : "") }]);
  if (!result.ok) throw new Error("Could not update launch options safely.");
  return { value: result.value.toString(), owned: on };
}

/** The launcher script `command` runs, wherever the library was when it was written; "" for anything else. */
const writtenScript = (command: string): string => {
  const words = parseRawWords(command);
  const first = words?.length ? parseLiteralWord(words[0]) : undefined;
  return first?.startsWith("/") && first.endsWith("/.gcm.bat") ? first : "";
};

/**
 * The launch options with their trainers where the library is now, or
 * undefined when nothing in them moved. `locate` says where each path of a
 * launcher in `folder` is today.
 */
export async function followLibrary(source: string, launcher: { path: string; legacy: string[]; home: string },
  locate: (paths: string[], folder: string) => Promise<string[]>): Promise<string | undefined> {
  const before = trainerCommand(source, launcher.home);
  if (!before) return undefined;
  const written = writtenScript(before);
  const scripts = [launcher.path, ...launcher.legacy, ...written ? [written] : []];
  const programs = launcherPrograms(before, ...scripts);
  if (!programs.length || !programs.every(program => program.startsWith("/"))) return undefined;
  const paths = [launcherCheatEngine(before, ...scripts), ...programs];
  const now = await locate(paths, written && folderOf(written));
  if (now.every((path, index) => path === paths[index]) && (!written || samePath(written, launcher.path))) return undefined;
  const [engine, ...moved] = now;
  const folders = [launcher.path, ...engine ? [engine] : [], ...moved].map(folderOf);
  return setTrainerCommand(source, launcherCommand(launcher.path, moved, engine), [...new Set(folders)],
    { script: launcher.path, scripts: scripts.slice(1), libraries: scripts.slice(1).map(folderOf), home: launcher.home });
}
