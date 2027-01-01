import { Focusable, PanelSectionRow } from "@decky/ui";
import { type ReactNode, useEffect, useRef, useSyncExternalStore } from "react";
import { Button, colors } from "./shell";

/**
 * A question or a long text in the Quick Access panel, in place of the panel's
 * content until it is answered. Not one of Steam's dialogs: the menu's window
 * is more than twice as wide as what the screen shows of it, and Steam puts a
 * dialog in the middle of the whole window, its buttons beyond the screen's edge.
 */
export interface Note {
  title: string;
  color?: string;
  content: ReactNode;
  /** The note stays until what `run` returns is done, so the panel then finds the answer recorded. */
  confirm: { label: string; run?: () => void | Promise<void> };
  /** Left out where there is nothing to choose; B then confirms. */
  cancel?: { label: string; run?: () => void };
  /** The running table it is about; it goes when that one is gone. */
  table?: string;
}

// Kept outside the panel, which is taken down whenever the menu closes.
let current: Note | undefined, answered: Note | undefined;
const listeners = new Set<() => void>();
const subscribe = (listener: () => void) => { listeners.add(listener); return () => { listeners.delete(listener); }; };
function publish(note: Note | undefined) {
  current = note;
  listeners.forEach(listener => listener());
}

/** Shows a note; one that is still open is given up for it. */
export function showNote(note: Note) {
  const before = current === answered ? undefined : current;
  publish(note);
  before?.cancel?.run?.();
}
/** Ends the note as its confirm or cancel button does; once. */
export function endNote(note: Note, answer: "confirm" | "cancel") {
  if (current !== note || answered === note) return;
  answered = note;
  const close = () => { answered = undefined; if (current === note) publish(undefined); };
  const done = (answer === "cancel" && note.cancel ? note.cancel : note.confirm).run?.();
  if (done) void done.finally(close); else close();
}
export const usePanelNote = () => useSyncExternalStore(subscribe, () => current);

export function PanelNote({ note }: { note: Note }) {
  const buttons = useRef<HTMLDivElement>(null);
  useEffect(() => { buttons.current?.querySelector<HTMLElement>(".DialogButton")?.focus(); }, [note]);
  const button = { width: "100%", height: 40 } as const;
  return <PanelSectionRow>
    <Focusable flow-children="column" aria-label={note.title} onCancelButton={() => endNote(note, "cancel")} style={{
      boxSizing: "border-box", padding: "14px", borderRadius: 4, background: "rgba(0,0,0,.28)", marginBottom: 14,
      display: "flex", flexDirection: "column", gap: 12,
    }}>
      <div style={{ fontSize: 16, lineHeight: 1.35, fontWeight: 700, color: note.color ?? colors.text, overflowWrap: "anywhere" }}>{note.title}</div>
      <div style={{ fontSize: 13, lineHeight: 1.6, color: "#dcdedf", overflowWrap: "anywhere" }}>{note.content}</div>
      <div ref={buttons} style={{ display: "flex", flexDirection: "column", gap: 8 }}>
        <Button primary style={button} onClick={() => endNote(note, "confirm")}>{note.confirm.label}</Button>
        {note.cancel && <Button style={button} onClick={() => endNote(note, "cancel")}>{note.cancel.label}</Button>}
      </div>
    </Focusable>
  </PanelSectionRow>;
}
