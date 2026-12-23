import { FileSelectionType, openFilePicker } from "@decky/api";
import { Focusable, PanelSectionRow, Spinner, TextField } from "@decky/ui";
import { type ReactNode, useEffect, useRef, useState } from "react";
import { PROGRAM_EXTENSIONS } from "../domain/fileTypes";
import { activeVersion, originLabel, programFiles } from "../domain/trainer";
import { isActiveJob, jobPercent, orderByName } from "../domain/trainerList";
import { trackDownload, useDownloads } from "../hooks/useDownloads";
import { useLibrary } from "../hooks/useLibrary";
import { useTrainerSearch } from "../hooks/useTrainerSearch";
import { downloadAndStart, type Game, startFile, startTrainer, useStartInGame } from "../startInGame";
import { cancelDownload, type DownloadJob, type LocalTrainer, type TrainerResult } from "../utils/backend";
import { errorMessage, getLanguage, useTranslations } from "../utils/i18n";
import { BackIcon, FolderIcon, SearchIcon } from "./icons";
import { Button, colors, jobStateLabel, Status } from "./shell";

const wide = { width: "100%", height: 44, justifyContent: "flex-start", padding: "0 12px", gap: 10 } as const;
const small = { height: 34, padding: "0 12px", fontSize: 13, flex: "0 0 auto" } as const;

/**
 * Starts a trainer or another program beside the game that runs now: one
 * found by the game's name, one downloaded for it before, or any file. It
 * runs this once; the launch options stay as they are. Tables are left out,
 * as Cheat Engine opens them from the launch options.
 */
export default function InGame({ game }: { game: Game }) {
  const t = useTranslations();
  const { library, loading } = useLibrary(game.appId, game.name);
  const { starting, error } = useStartInGame(game.appId);
  const [searching, setSearching] = useState(false);
  const name = game.name || library?.game_name || "";
  const directory = library?.directory || "";

  async function pick() {
    let path: string;
    try {
      const picked = await openFilePicker(FileSelectionType.FILE, "/home", true, true, undefined, PROGRAM_EXTENSIONS);
      path = picked.realpath || picked.path;
    } catch { return; }
    await startFile(game.appId, path);
  }
  const pickButton = <Button style={wide} disabled={starting} onClick={() => { void pick(); }}><FolderIcon size={16} />{t.startFile}</Button>;
  const start = (trainer: LocalTrainer, file: string) =>
    <Button style={small} disabled={starting} onClick={() => { void startTrainer(game.appId, directory, trainer, file); }}>{t.startNow}</Button>;
  const programs = orderByName(library?.trainers || [], getLanguage()).filter(trainer => !trainer.missing)
    .flatMap(trainer => programFiles(trainer).map((file, _, files) => ({ trainer, file, only: files.length === 1 })));

  return <PanelSectionRow>
    <Focusable flow-children="column" aria-label={t.startBeside}
      {...(searching ? { onCancelButton: () => setSearching(false), onCancelActionDescription: t.back } : {})} style={{
      boxSizing: "border-box", padding: "12px 14px", borderRadius: 4, background: "rgba(0,0,0,.28)", marginBottom: 14,
      display: "flex", flexDirection: "column", gap: 8,
    }}>
      {searching
        ? <Search game={{ appId: game.appId, name }} trainers={library?.trainers || []} directory={directory} ready={Boolean(library?.success) && !loading}
          start={start} pickButton={pickButton} onBack={() => setSearching(false)} />
        : <>
          <div style={{ fontSize: 12, color: colors.muted, overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}>
            {[t.runningNow, name].filter(Boolean).join(" · ")}</div>
          <Button style={wide} onClick={() => setSearching(true)}><SearchIcon size={16} />{t.searchTitle}</Button>
          {pickButton}
          {programs.map(({ trainer, file, only }) => <Item key={`${trainer.id}:${file}`} title={trainer.name}
            detail={only ? trainer.version : file}>{start(trainer, file)}</Item>)}
        </>}
      {starting && <div role="status" style={{ fontSize: 12, color: colors.muted }}>{t.trainerStarting}</div>}
      <Status message={error ? errorMessage(error, t) : undefined} />
    </Focusable>
  </PanelSectionRow>;
}

/** One trainer in the narrow panel: its name on up to two lines and one button. */
function Item({ title, detail, children }: { title: string; detail?: ReactNode; children: ReactNode }) {
  return <Focusable flow-children="row" style={{
    display: "flex", alignItems: "center", gap: 10, paddingTop: 8, borderTop: `1px solid ${colors.line}`,
  }}>
    <div style={{ flex: "1 1 auto", minWidth: 0, display: "flex", flexDirection: "column", gap: 2 }}>
      <div style={{
        fontSize: 13, lineHeight: 1.35, color: colors.text, overflow: "hidden", overflowWrap: "anywhere",
        display: "-webkit-box", WebkitLineClamp: 2, WebkitBoxOrient: "vertical",
      }}>{title}</div>
      {detail && <div style={{ fontSize: 11, color: colors.muted, overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}>{detail}</div>}
    </div>
    {children}
  </Focusable>;
}

function Search({ game, trainers, directory, ready, start, pickButton, onBack }: {
  game: Game; trainers: LocalTrainer[]; directory: string; ready: boolean;
  start: (trainer: LocalTrainer, file: string) => ReactNode; pickButton: ReactNode; onBack: () => void;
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
  function result(trainer: TrainerResult) {
    const job = activeVersion(trainer, jobs);
    if (job) return <Item key={trainer.id} title={trainer.trainer_name}
      detail={<span style={{ color: colors.accentText }}>{jobStateLabel(t, job, jobPercent(job))}</span>}>
      <Button style={small} disabled={!isActiveJob(job)} onClick={() => { void cancel(job); }}>{t.cancel}</Button></Item>;
    const local = trainers.find(item => item.trainer_id === trainer.id && (item.version || "") === (trainer.version || ""));
    const programs = local && !local.missing ? programFiles(local) : [];
    return <Item key={trainer.id} title={trainer.trainer_name}
      detail={[trainer.version, originLabel(trainer.origin), trainer.author].filter(Boolean).join(" · ")}>
      {local && programs.length === 1 ? start(local, programs[0])
        // One with several programs is started from the list behind this page.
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
  </>;
}
