import { useEffect } from "react";
import { acknowledgeTestNotice, getTestNotice, logFrontend } from "../utils/backend";
import { useTranslations } from "../utils/i18n";
import { showNote } from "./PanelNote";
import { colors } from "./shell";

// Asked once per plugin load; the backend remembers across loads which test
// build the player has seen.
let asked = false;

/**
 * For trying the notice by hand: nothing in the plugin calls it. From Steam's
 * developer console, while the plugin's panel is open:
 * `deckyGcmTest.showNotice()`.
 */
declare global { var deckyGcmTest: { showNotice: (version?: string) => void } | undefined }

/**
 * Warns once after a test build is installed, the first time the Quick Access
 * menu shows the plugin. Releases ship it too, but the backend never has a
 * notice for them. It stays until the player confirms it.
 */
export function TestBuildNotice() {
  const t = useTranslations();
  const show = (version: string, run?: () => void) => showNote({
    title: t.testBuildTitle(version), color: colors.warning, content: t.testBuildNotice, confirm: { label: t.testBuildOk, run },
  });
  useEffect(() => {
    globalThis.deckyGcmTest = { showNotice: (version = "0.0.0-test") => show(version) };
    return () => { delete globalThis.deckyGcmTest; };
  }, [t]);
  useEffect(() => {
    if (asked) return;
    asked = true;
    getTestNotice().then(version => {
      if (version) show(version, () => {
        void acknowledgeTestNotice().then(result => {
          if (!result.success) logFrontend("warning", `Could not record the test build notice: ${result.error}`);
        }).catch(error => logFrontend("warning", "Could not record the test build notice", error));
      });
    }).catch(error => {
      asked = false;
      logFrontend("warning", "Could not show the test build notice", error);
    });
  }, []);
  return null;
}
