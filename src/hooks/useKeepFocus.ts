import { RefObject, useEffect, useLayoutEffect, useRef } from "react";

const FOCUSABLE = ".gcm-row-main, .DialogButton:not(.Disabled)";
/** Gives a controller the first control in `element` that can be pressed; false when there is none. */
export function focusFirst(element: HTMLElement | null | undefined): boolean {
  const first = element?.querySelector<HTMLElement>(FOCUSABLE);
  first?.focus();
  return Boolean(first);
}

/**
 * Keeps a controller's place in a list of rows. When the focused element goes
 * away (a finished download's Cancel button, a deleted row), Steam focuses
 * nothing and the next press lands in the menu beside the page; the row now in
 * its place takes the focus instead.
 */
export function useKeepFocus(list: RefObject<HTMLElement | null>) {
  const last = useRef<{ element: Element; row: number } | undefined>(undefined);
  const rows = () => [...list.current?.querySelectorAll<HTMLElement>(".gcm-row") ?? []];
  useEffect(() => {
    const element = list.current;
    if (!element) return;
    const note = ({ target }: FocusEvent) => {
      last.current = { element: target as Element, row: rows().findIndex(row => row.contains(target as Node)) };
    };
    element.addEventListener("focusin", note);
    return () => element.removeEventListener("focusin", note);
  });
  useLayoutEffect(() => {
    if (!last.current || last.current.element.isConnected) return;
    const { row } = last.current;
    last.current = undefined;
    const page = list.current?.ownerDocument;
    if (!page || (page.activeElement && page.activeElement !== page.body)) return;
    const now = rows();
    focusFirst(now[Math.min(Math.max(row, 0), now.length - 1)]);
  });
}
