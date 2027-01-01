import { useTranslations, errorMessage } from "../utils/i18n";
import { Focusable, Spinner, TextField } from "@decky/ui";
import { useEffect, useRef, useState } from "react";
import {
  cancelDownload, DownloadJob, downloadTrainer, TrainerResult,
} from "../utils/backend";
import { focusFirst } from "../hooks/useKeepFocus";
import { useLibrary, invalidateLibrary } from "../hooks/useLibrary";
import { trackDownload, useDownloads } from "../hooks/useDownloads";
import { downloadCheatEngine, useCheatEngine } from "../hooks/useCheatEngine";
import { useTrainerSearch } from "../hooks/useTrainerSearch";
import { databaseDate } from "../domain/search";
import { chooseWhenDone } from "../chooseDownload";
import { activeVersion, downloadedVersion, failedVersion, originLabel, unreadDownloads } from "../domain/trainer";
import { isActiveJob, jobPercent } from "../domain/trainerList";
import { Button, colors, jobStateLabel, Progress, Row, Status } from "./shell";
import { CheckIcon, InfoIcon } from "./icons";

export default function TrainerSearch({ appId, initialKeyword }: { appId: string; initialKeyword: string }) {
  const t = useTranslations();
  const { library, loading: libraryLoading, error } = useLibrary(appId, initialKeyword);
  const jobs = useDownloads();
  const engine = useCheatEngine();
  // The finished downloads a completed read of the library has covered: the ones
  // from before this page opened, then those finished each time a read completes.
  const done = () => jobs.filter(job => job.state === "done").map(job => job.id);
  const [read] = useState(() => new Set(done()));
  useEffect(() => { if (!libraryLoading) done().forEach(id => read.add(id)); }, [libraryLoading]);
  const unread = libraryLoading ? unreadDownloads(jobs, appId, read) : [];
  const [keyword, setKeyword] = useState(initialKeyword);
  const { results, message, setMessage, searching, searched, database, search } = useTrainerSearch(appId, initialKeyword, library?.game_name);
  const [starting, setStarting] = useState(new Set<string>());
  const list = useRef<HTMLDivElement>(null);
  const initialized = useRef(false);
  useEffect(() => {
    const name = initialKeyword || library?.game_name;
    if (name && !initialized.current) {
      initialized.current = true;
      setKeyword(name);
      void search(name, true);
    }
  }, [initialKeyword, library?.game_name]);
  // New results take the focus, so the first one is a press away. Their buttons
  // can be pressed once the library has been read.
  const ready = Boolean(library?.success);
  useEffect(() => { if (results.length && ready) focusFirst(list.current); }, [results, ready]);
  const [cancelling, setCancelling] = useState(new Set<string>());
  async function cancel(job: DownloadJob) {
    const jobId = job.id;
    setCancelling(previous => new Set(previous).add(jobId));
    try { trackDownload(await cancelDownload({ appId: job.app_ids.includes(appId) ? appId : job.app_ids[0] || "", jobId })); }
    catch (error) {
      setMessage(error instanceof Error ? error.message : "unknownError");
      setCancelling(previous => { const next = new Set(previous); next.delete(jobId); return next; });
    }
  }
  // A table without Cheat Engine installed downloads Cheat Engine first.
  async function download(trainer: TrainerResult) {
    setStarting(previous => new Set(previous).add(trainer.id));
    try {
      if (trainer.table && engine && !engine.installed) {
        const job = await downloadCheatEngine();
        if (job) trackDownload(job);
      }
      // The name the game folder is made with when Steam has no manifest for the game.
      const response = await downloadTrainer(trainer.id, appId, library?.directory || "", trainer.version, library?.game_name || initialKeyword || "");
      if (!response.success || !response.job) {
        if (response.error === "library_changed") invalidateLibrary();
        throw new Error(response.error || "Could not start download.");
      }
      trackDownload(response.job);
      void chooseWhenDone(response.job.id, appId, library?.game_name || initialKeyword);
    } catch (error) { setMessage(error instanceof Error ? error.message : "unknownError"); }
    finally { setStarting(previous => { const next = new Set(previous); next.delete(trainer.id); return next; }); }
  }
  return <Focusable flow-children="column">
    <Focusable flow-children="row" style={{ display: "flex", gap: 8, alignItems: "center", marginBottom: 16 }}>
      <div style={{ flex: "1 1 auto", minWidth: 0 }}>
        <TextField aria-label={t.gameName} placeholder={t.gameName} value={keyword}
          onChange={event => { initialized.current = true; setKeyword(event.target.value); }} />
      </div>
      <Button primary style={{ height: 44, padding: "0 22px", fontSize: 15, fontWeight: 500 }} disabled={searching || !keyword.trim()} onClick={() => { void search(keyword); }}>
        {searching ? t.searching : t.search}</Button>
    </Focusable>
    {searching && <Spinner style={{ height: 32 }} />}
    <Status message={message || error ? errorMessage(message || error, t) : undefined} tone={message === "noResults" ? "warning" : undefined} />
    {searched && results.length > 0 && <div style={{ fontSize: 12, color: colors.muted, padding: "0 4px 16px" }}>
      {t.foundCount(results.length)}{databaseDate(database) && ` · ${t.databaseDate(databaseDate(database))}`}</div>}
    <div ref={list}>{results.map(trainer => {
      const installed = downloadedVersion(trainer, library?.trainers || [], unread);
      const otherVersion = library?.trainers?.some(item => item.trainer_id === trainer.id);
      const job = activeVersion(trainer, jobs);
      const failed = job || installed ? undefined : failedVersion(trainer, jobs);
      const percent = jobPercent(job);
      const details = [trainer.version, trainer.table ? t.tableLabel : originLabel(trainer.origin), trainer.author, otherVersion && !installed ? t.otherVersionInstalled : ""]
        .filter(Boolean).join(" · ");
      const description = job ? <span style={{ color: colors.accentText }}>{jobStateLabel(t, job, percent)}</span>
        : failed ? <span style={{ color: colors.warning }}>{jobStateLabel(t, failed, 0)}{failed.error && ` · ${errorMessage(failed.error, t)}`}</span>
        : trainer.table ? <>{details} · {t.cheatEngineRequired}{engine && !engine.installed && <span style={{ color: colors.warning }}> · {t.ceDownloadsWith}</span>}</>
        : details;
      const small = { height: 36, padding: "0 16px", fontSize: 13 } as const;
      return <Row key={trainer.id} tall title={trainer.trainer_name} description={description} wrap={Boolean(failed)}
        footer={job ? <Progress percent={percent} label={trainer.trainer_name} /> : undefined}>
        {/* One button all along: a controller keeps its place when a download ends. */}
        {installed ? <Button ghost style={{ ...small, padding: "0 14px", color: colors.muted }}><CheckIcon size={14} />{t.downloaded}</Button>
          : job ? <Button ghost style={{ ...small, padding: "0 14px" }}
            disabled={cancelling.has(job.id) || !isActiveJob(job)}
            onClick={() => { void cancel(job); }}>{cancelling.has(job.id) ? t.cancelling : t.cancel}</Button>
          : <Button style={small} disabled={starting.has(trainer.id) || !ready} onClick={() => { void download(trainer); }}>
            {starting.has(trainer.id) ? t.starting : failed ? t.retry : t.download}</Button>}
      </Row>;
    })}</div>
    {results.length > 0 && <div style={{ borderTop: `1px solid ${colors.line}` }} />}
    <div style={{ display: "flex", alignItems: "center", gap: 10, marginTop: 16, padding: "12px 14px", borderRadius: 4, background: colors.surface, fontSize: 13, color: "#a9b1b8" }}>
      <InfoIcon size={16} />{t.searchHint}</div>
  </Focusable>;
}
