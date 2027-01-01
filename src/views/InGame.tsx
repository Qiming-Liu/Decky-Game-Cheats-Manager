import { FileSelectionType, openFilePicker } from "@decky/api";
import { Focusable, PanelSectionRow, Spinner, TextField } from "@decky/ui";
import { type ReactNode, useEffect, useRef, useState } from "react";
import { PROGRAM_EXTENSIONS } from "../domain/fileTypes";
import { activeVersion, originLabel, programFiles } from "../domain/trainer";
import { isActiveJob, jobPercent, orderByName } from "../domain/trainerList";
import { trackDownload, useDownloads } from "../hooks/useDownloads";
import { focusFirst } from "../hooks/useKeepFocus";
import { useLibrary } from "../hooks/useLibrary";
import { useTrainerSearch } from "../hooks/useTrainerSearch";
import { downloadAndStart, type Game, rowOf, startCheatEngine, startFile, startTrainer, useStartInGame } from "../startInGame";
import { cancelDownload, type DownloadJob, type LocalTrainer, type TrainerResult } from "../utils/backend";
import { errorMessage, getLanguage, useTranslations } from "../utils/i18n";
import { trainerFolder } from "../utils/picker";
import { BackIcon, DownloadIcon, FolderIcon, PlayIcon, SearchIcon } from "./icons";
import { Button, colors, jobStateLabel, Status } from "./shell";

const wide = { width: "100%", height: 44, justifyContent: "flex-start", padding: "0 12px", gap: 10 } as const;
const small = { height: 34, padding: "0 12px", fontSize: 13, flex: "0 0 auto" } as const;

/**
 * Starts a trainer or another program beside the game that runs now: one
 * found by the game's name, one downloaded for it before, any file, or Cheat
 * Engine. It runs this once; the launch options stay as they are. Tables are
 * left out, as Cheat Engine opens them from the launch options.
 */
export default function InGame({ game }: { game: Game }) {
  const t = useTranslations();
  const { library, loading, refresh } = useLibrary(game.appId, game.name);
  const { starting, error, row } = useStartInGame(game.appId);
  const [page, setPage] = useState<"" | "search" | "downloaded">("");
  // Going back puts a controller on the option it came from; the focused button is gone by then.
  const options = { search: useRef<HTMLDivElement>(null), downloaded: useRef<HTMLDivElement>(null) };
  const before = useRef(page);
  useEffect(() => {
    const left = before.current;
    before.current = page;
    if (page || !left) return;
    // After Steam has dealt with the button that went away; until then it takes the focus back.
    const timer = window.setTimeout(() => focusFirst(options[left].current), 50);
    return () => window.clearTimeout(timer);
  }, [page]);
  const name = game.name || library?.game_name || "";
  const directory = library?.directory || "";

  async function pick() {
    let path: string;
    try {
      const picked = await openFilePicker(FileSelectionType.FILE, await trainerFolder(directory), true, true, undefined, PROGRAM_EXTENSIONS);
      path = picked.realpath || picked.path;
    } catch { return; }
    await startFile(game.appId, path);
  }
  const pickButton = <Button style={wide} disabled={starting} onClick={() => { void pick(); }}><FolderIcon size={16} />{t.startFile}</Button>;
  const start = (trainer: LocalTrainer, file: string) =>
    <Button style={small} disabled={starting} onClick={() => { void startTrainer(game.appId, directory, trainer, file); }}>{t.startNow}</Button>;
  const programs = orderByName(library?.trainers || [], getLanguage()).filter(trainer => !trainer.missing)
    .flatMap(trainer => programFiles(trainer).map((file, _, files) => ({ trainer, file, only: files.length === 1 })));

  const failure = error ? errorMessage(error, t) : undefined;
  // Below its own row: under a long list it would be off the screen. A failed search result's is not
  // shown among the downloaded ones, where it would look like the last one's.
  const inList = page === "search" || (page === "downloaded" && Boolean(row));

  return <PanelSectionRow>
    <Focusable flow-children="column" aria-label={t.startBeside}
      {...(page ? { onCancelButton: () => setPage(""), onCancelActionDescription: t.back } : {})} style={{
      boxSizing: "border-box", padding: "12px 14px", borderRadius: 4, background: "rgba(0,0,0,.28)", marginBottom: 14,
      display: "flex", flexDirection: "column", gap: 8,
    }}>
      {page === "search"
        ? <Search game={{ appId: game.appId, name }} trainers={library?.trainers || []} directory={directory} ready={Boolean(library?.success) && !loading}
          start={start} failure={failure} failedRow={row} pickButton={pickButton} onBack={() => setPage("")} />
        : page === "downloaded"
        ? <Downloaded onBack={() => setPage("")}>
          {programs.map(({ trainer, file, only }) => <Item key={rowOf(trainer, file)} title={trainer.name} whole={!only}
            failure={rowOf(trainer, file) === row ? failure : undefined} detail={only ? trainer.version : file}>{start(trainer, file)}</Item>)}
          {!programs.length && !loading && <Status message={t.nothingDownloaded} />}
        </Downloaded>
        : <>
          <div style={{ fontSize: 12, color: colors.muted, overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}>
            {[t.runningNow, name].filter(Boolean).join(" · ")}</div>
          <div ref={options.search}>
            <Button style={wide} onClick={() => setPage("search")}><SearchIcon size={16} />{t.searchTitle}</Button></div>
          <div ref={options.downloaded}>
            <Button style={wide} onClick={() => { void refresh(); setPage("downloaded"); }}><DownloadIcon size={16} />{t.startDownloaded}</Button></div>
          {pickButton}
          <Button style={wide} disabled={starting} onClick={() => { void startCheatEngine(game.appId); }}><PlayIcon size={16} />{t.startCheatEngine}</Button>
        </>}
      {starting && <div role="status" style={{ fontSize: 12, color: colors.muted }}>{t.trainerStarting}</div>}
      {!inList && <Status message={failure} />}
    </Focusable>
  </PanelSectionRow>;
}

/** The trainers downloaded for the game, behind an option of their own; the focus follows into it. */
function Downloaded({ onBack, children }: { onBack: () => void; children: ReactNode }) {
  const t = useTranslations();
  const list = useRef<HTMLDivElement>(null);
  // The first trainer, or the way back when there is none.
  useEffect(() => {
    const buttons = list.current?.querySelectorAll<HTMLElement>(".DialogButton:not(.Disabled)");
    (buttons?.[1] ?? buttons?.[0])?.focus();
  }, []);
  return <div ref={list} style={{ display: "flex", flexDirection: "column", gap: 8 }}>
    <Button ghost style={{ ...wide, height: 36, padding: "0 4px" }} onClick={onBack}><BackIcon size={16} />{t.back}</Button>
    {children}
  </div>;
}

/**
 * One trainer in the narrow panel: its name on up to two lines, one button, and why its start failed.
 * `whole` shows all of the detail: file names of one trainer often differ only at their end.
 */
function Item({ title, detail, whole, failure, children }: {
  title: string; detail?: ReactNode; whole?: boolean; failure?: string; children: ReactNode;
}) {
  const reason = useRef<HTMLDivElement>(null);
  useEffect(() => { if (failure) reason.current?.scrollIntoView({ block: "nearest" }); }, [failure]);
  return <><Focusable flow-children="row" style={{
    display: "flex", alignItems: "center", gap: 10, paddingTop: 8, borderTop: `1px solid ${colors.line}`,
  }}>
    <div style={{ flex: "1 1 auto", minWidth: 0, display: "flex", flexDirection: "column", gap: 2 }}>
      <div style={{
        fontSize: 13, lineHeight: 1.35, color: colors.text, overflow: "hidden", overflowWrap: "anywhere",
        display: "-webkit-box", WebkitLineClamp: 2, WebkitBoxOrient: "vertical",
      }}>{title}</div>
      {detail && <div style={{
        fontSize: 11, color: colors.muted, overflow: "hidden",
        ...(whole ? { overflowWrap: "anywhere" } : { textOverflow: "ellipsis", whiteSpace: "nowrap" }),
      }}>{detail}</div>}
    </div>
    {children}
  </Focusable>{failure && <div ref={reason}><Status message={failure} /></div>}</>;
}

function Search({ game, trainers, directory, ready, start, failure, failedRow, pickButton, onBack }: {
  game: Game; trainers: LocalTrainer[]; directory: string; ready: boolean;
  start: (trainer: LocalTrainer, file: string) => ReactNode; failure?: string; failedRow?: string; pickButton: ReactNode; onBack: () => void;
}) {
  const t = useTranslations();
  const jobs = useDownloads();
  const [keyword, setKeyword] = useState(game.name);
  const { results, message, setMessage, searching, searched, search } = useTrainerSearch(game.appId, game.name);
  const [asked, setAsked] = useState(new Set<string>());
  const list = useRef<HTMLDivElement>(null);
  useEffect(() => { void search(game.name); }, []);
  // New results take the focus, so the first one is a press away.
  useEffect(() => {
    if (results.length) list.current?.querySelector<HTMLElement>(".DialogButton:not(.Disabled)")?.focus();
  }, [results]);
  const found = results.filter(trainer => !trainer.table);
  const nothing = searched && !searching && !found.length && (!message || message === "noResults");

  async function download(trainer: TrainerResult) {
    setAsked(previous => new Set(previous).add(trainer.id));
    await downloadAndStart(game, directory, trainer);
    setAsked(previous => { const next = new Set(previous); next.delete(trainer.id); return next; });
  }
  async function cancel(job: DownloadJob) {
    try { trackDownload(await cancelDownload({ appId: job.app_ids.includes(game.appId) ? game.appId : job.app_ids[0] || "", jobId: job.id })); }
    catch (error) { setMessage(error instanceof Error ? error.message : "unknownError"); }
  }
  const localOf = (trainer: TrainerResult) =>
    trainers.find(item => item.trainer_id === trainer.id && (item.version || "") === (trainer.version || ""));
  const failed = (trainer: TrainerResult) => {
    const local = localOf(trainer);
    return Boolean(failure && failedRow) && (failedRow === trainer.id || Boolean(local && programFiles(local).some(file => rowOf(local, file) === failedRow)));
  };
  function result(trainer: TrainerResult) {
    const job = activeVersion(trainer, jobs);
    if (job) return <Item key={trainer.id} title={trainer.trainer_name}
      detail={<span style={{ color: colors.accentText }}>{jobStateLabel(t, job, jobPercent(job))}</span>}>
      <Button style={small} disabled={!isActiveJob(job)} onClick={() => { void cancel(job); }}>{t.cancel}</Button></Item>;
    const local = localOf(trainer);
    const programs = local && !local.missing ? programFiles(local) : [];
    return <Item key={trainer.id} title={trainer.trainer_name} failure={failed(trainer) ? failure : undefined}
      detail={[trainer.version, originLabel(trainer.origin), trainer.author].filter(Boolean).join(" · ")}>
      {local && programs.length === 1 ? start(local, programs[0])
        // One with several programs is started from the list of downloaded trainers.
        : programs.length ? <span style={{ fontSize: 12, color: colors.muted, flex: "0 0 auto" }}>{t.downloaded}</span>
        : <Button style={small} disabled={!ready || asked.has(trainer.id)} onClick={() => { void download(trainer); }}>{t.downloadAndStart}</Button>}
    </Item>;
  }
  return <>
    <Button ghost style={{ ...wide, height: 36, padding: "0 4px" }} onClick={onBack}><BackIcon size={16} />{t.back}</Button>
    <TextField aria-label={t.gameName} placeholder={t.gameName} value={keyword} onChange={event => setKeyword(event.target.value)} />
    <Button primary style={{ width: "100%" }} disabled={searching || !keyword.trim()} onClick={() => { void search(keyword); }}>
      {searching ? t.searching : t.search}</Button>
    {searching && <Spinner style={{ height: 28 }} />}
    <Status message={nothing ? t.noResults : message ? errorMessage(message, t) : undefined} tone={nothing ? "warning" : undefined} />
    {nothing && pickButton}
    <div ref={list} style={{ display: "flex", flexDirection: "column", gap: 8 }}>{found.map(result)}</div>
    {!found.some(failed) && <Status message={failure} />}
  </>;
}
