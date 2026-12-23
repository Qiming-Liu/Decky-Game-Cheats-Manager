import { useEffect, useRef, useState } from "react";
import { rankResults } from "../domain/search";
import { type DatabaseStatus, getDatabaseStatus, logFrontend, searchTrainers, type TrainerResult } from "../utils/backend";
import { getSearchLanguage, initLanguage } from "../utils/i18n";

/**
 * Searches the trainer database; a newer search replaces the one still running.
 * `gameNames` are the names of the game `appId`: they help to rank the results,
 * and a search for one of them also finds the game by its Steam ID.
 */
export function useTrainerSearch(appId: string, ...gameNames: (string | undefined)[]) {
  const [results, setResults] = useState<TrainerResult[]>([]);
  const [message, setMessage] = useState("");
  const [searching, setSearching] = useState(false);
  const [searched, setSearched] = useState(false);
  const [database, setDatabase] = useState<DatabaseStatus>();
  const sequence = useRef(0);
  /** `cachedOnly` does nothing until the database has been downloaded once. */
  async function search(query: string, cachedOnly = false) {
    if (!query.trim()) return;
    const request = ++sequence.current;
    setSearching(true); setMessage(""); setResults([]);
    try {
      const status = await getDatabaseStatus().catch(() => undefined);
      if (request === sequence.current) setDatabase(status);
      if (cachedOnly && !status?.ready) return;
      if (request !== sequence.current) return;
      await initLanguage();
      if (request !== sequence.current) return;
      const response = await searchTrainers(query, getSearchLanguage(),
        gameNames.some(name => name?.trim() === query.trim()) ? appId : "");
      if (request !== sequence.current) return;
      setSearched(true);
      if (!response.success) setMessage(response.error || "searchFailed");
      else { setResults(rankResults(response.results, [query, ...gameNames, ...response.names ?? []])); if (!response.results.length) setMessage("noResults"); }
    } catch (error) {
      logFrontend("error", "Trainer search failed", error);
      if (request === sequence.current) setMessage("searchFailed");
    }
    finally { if (request === sequence.current) setSearching(false); }
  }
  useEffect(() => () => { sequence.current++; }, []);
  return { results, message, setMessage, searching, searched, database, search };
}
