// Trainer search results: their order, and the date of the database they came from.
import type { DatabaseStatus, TrainerResult } from "../utils/backend";

const ROMAN: Record<string, string> = {
  ii: "2", iii: "3", iv: "4", v: "5", vi: "6", vii: "7", viii: "8", ix: "9", x: "10",
  xi: "11", xii: "12", xiii: "13", xiv: "14", xv: "15", xvi: "16",
};
/** Letters and digits only: full-width forms, accents, trademark signs and Roman numerals do not tell names apart. */
const normalize = (text: string) => text.replace(/[™®©℠]/g, "").normalize("NFKD").toLowerCase()
  .replace(/\p{M}+/gu, "")
  .replace(/(?<![a-z0-9])[ivx]+(?![a-z0-9])/g, word => ROMAN[word] ?? word)
  .replace(/[^\p{L}\p{N}]+/gu, "");

/**
 * Results whose game name is one of the `names` come first, then those that
 * begin with one, then those one begins with, then by substring. Ties keep
 * the database's order.
 */
export function rankResults<T extends Pick<TrainerResult, "game_name" | "trainer_name">>(
  results: readonly T[], names: readonly (string | undefined)[]): T[] {
  const targets = names.map(name => normalize(name || "")).filter(Boolean);
  const closeness = (name: string) => !name ? 4 : Math.min(4, ...targets.map(target => name === target ? 0
    : name.startsWith(target) ? 1 : target.startsWith(name) ? 2 : name.includes(target) || target.includes(name) ? 3 : 4));
  // The database names games in English; the trainer name holds the
  // localized title in 《》, which is what a localized search matches.
  const match = (result: T) => Math.min(
    closeness(normalize(result.game_name)), closeness(normalize(/《(.+?)》/.exec(result.trainer_name)?.[1] || "")));
  return results.map((result, index) => ({ result, index, score: match(result) }))
    .sort((a, b) => a.score - b.score || a.index - b.index).map(item => item.result);
}

/** The newest database file's date as MM-DD, or "" when nothing was downloaded. */
export function databaseDate(status?: Pick<DatabaseStatus, "files">): string {
  const newest = Math.max(0, ...Object.values(status?.files || {})
    .filter((value): value is number => typeof value === "number" && Number.isFinite(value)));
  if (!newest) return "";
  const date = new Date(newest * 1000);
  return `${String(date.getMonth() + 1).padStart(2, "0")}-${String(date.getDate()).padStart(2, "0")}`;
}
