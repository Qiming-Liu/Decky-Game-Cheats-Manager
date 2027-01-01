import { useEffect, useSyncExternalStore } from "react";
import { en, zhCN, zhTW, Translations } from "./locales";

export const PLUGIN_NAME = "DeckyGCM";
export type Locale = "en" | "zh-CN" | "zh-TW";
let currentLocale: Locale = "en";
let pending: Promise<void> | undefined;
const listeners = new Set<() => void>();
const subscribe = (listener: () => void) => {
  listeners.add(listener);
  return () => { listeners.delete(listener); };
};

export function steamLocale(language: unknown): Locale {
  if (typeof language !== "string") return "en";
  const normalized = language.trim().toLowerCase().replace(/_/g, "-");
  if (["schinese", "zh-cn", "zh-sg", "zh-hans", "zh-hans-cn", "zh"].includes(normalized)) return "zh-CN";
  if (["tchinese", "zh-tw", "zh-hk", "zh-mo", "zh-hant", "zh-hant-tw", "zh-hant-hk"].includes(normalized)) return "zh-TW";
  return "en";
}

export function initLanguage(): Promise<void> {
  if (pending) return pending;
  pending = (async () => {
    try {
      const next = steamLocale(await SteamClient.Settings.GetCurrentLanguage());
      if (next !== currentLocale) {
        currentLocale = next;
        listeners.forEach(listener => listener());
      }
    } catch {
      // Keep the last detected language if Steam is temporarily unavailable.
    }
  })().finally(() => { pending = undefined; });
  return pending;
}

export function getLanguage(): Locale { return currentLocale; }
// GCM's catalog worker supports English and Chinese, independent of UI script.
export function getSearchLanguage(): "en" | "zh" { return currentLocale === "en" ? "en" : "zh"; }
export function translations(locale: Locale = currentLocale): Translations {
  return locale === "zh-CN" ? zhCN : locale === "zh-TW" ? zhTW : en;
}
export function useTranslations(): Translations {
  const locale = useSyncExternalStore(subscribe, getLanguage);
  useEffect(() => { void initLanguage(); }, []);
  return translations(locale);
}
export const menuItemLabel = () => PLUGIN_NAME;

// Older backend errors remain English or machine codes. Translate known values
// at the presentation boundary without changing identifiers or diagnostic logs.
const errorKeys: Record<string, keyof Translations> = {
  library_unavailable: "libraryUnavailable", library_changed: "libraryChanged",
  library_conflict: "libraryConflict",
  invalid_app_id: "invalidAppId", invalid_program_path: "invalidProgramPath", unknown_trainer: "trainerMissing",
  plugin_stopping: "stopping", keyword_too_short: "keywordTooShort", database_missing: "databaseMissing",
  "Trainer no longer exists. Refresh the library.": "trainerMissing",
  "Unknown trainer file.": "unknownFile",
  "Choose an .exe or .bat program. Cheat Tables are not supported yet.": "selectFile",
  "Choose an .exe, .bat or .ct file.": "selectFile",
  "Choose an .exe file.": "selectFile",
  cheat_engine_missing: "cheatEngineMissing", cheat_engine_unlisted: "cheatEngineUnlisted",
  "The table file could not be read.": "tableUnreadable", "The table file is too large.": "tableUnreadable",
  "This trainer is shared with another game and cannot be deleted here.": "sharedTrainer",
  "Trainer is outside the current library.": "outsideLibrary",
  "The trainer trash folder is not owned by this plugin.": "foreignTrash",
  "The trainer trash path must be a regular folder.": "foreignTrash",
  "Only trainers downloaded or imported by this plugin can be deleted.": "unmanagedTrainer",
  "Unknown download for this game.": "unknownDownload",
  "No .exe or .CT trainer files found in the download.": "noTrainerFiles",
  "No GCM data source configured": "dataSourceMissing",
  "Could not load GCM authentication configuration": "dataSourceInvalid",
  "GCM authentication failed": "authenticationFailed",
  "Could not connect to GCM server": "connectionFailed",
  "Could not connect to server": "connectionFailed",
  "Server request timed out": "connectionFailed",
  "Download stream interrupted": "downloadIncomplete",
  "GCM download failed verification": "downloadIncomplete",
  "GCM server request failed": "serverError",
  "GCM request rate limited": "rateLimited",
  "GCM server rate limit reached": "rateLimited",
  "GCM authentication is waiting before retrying": "connectionFailed",
  unsupported_launcher: "unsupportedLauncher",
  unconfigured: "dataSourceMissing", invalid_config: "dataSourceInvalid", auth_failed: "authenticationFailed",
  connection_failed: "connectionFailed", rate_limited: "rateLimited", server_error: "serverError",
  "Invalid trainer database format": "invalidDatabase",
  "Unsafe path in trainer archive.": "invalidArchive",
  "Trainer archive contains too many files.": "invalidArchive",
  "Trainer archive is too large.": "invalidArchive",
  "Links and special files are not allowed in trainer archives.": "invalidArchive",
  "Trainer archive has no file content.": "invalidArchive",
  "The trainer archive is damaged.": "invalidArchive",
  "Server returned no valid download URL": "serverError",
  "Choose a valid absolute Linux program path without special characters.": "invalidProgramPath",
};

// Errors that carry a number or a path: HTTP states, and Python's for a full disk.
const patterns: [RegExp, keyof Translations][] = [
  [/^HTTP 429$/, "rateLimited"], [/^HTTP \d{3}$/, "serverError"], [/^\[Errno (28|122)\]/, "diskFull"],
];

/** The translation key of a backend error, when it is a known one. */
export function errorKey(error: unknown): keyof Translations | undefined {
  const message = error instanceof Error ? error.message : typeof error === "string" ? error : "";
  return (Object.prototype.hasOwnProperty.call(en, message) ? message as keyof Translations : undefined)
    || errorKeys[message] || patterns.find(([pattern]) => pattern.test(message))?.[1] || (Object.keys(en) as (keyof Translations)[]).find(key => en[key] === message);
}

export function errorMessage(error: unknown, t: Translations = translations()): string {
  const key = errorKey(error);
  const value = key && t[key];
  return typeof value === "string" ? value : t.unknownError;
}
