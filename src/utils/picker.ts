import { pickerStart } from "../domain/paths";
import { getLauncherPaths } from "./backend";

/** Where a trainer is picked: in the library folder, or in the player's files while that is unknown. */
export const trainerFolder = async (library: string | undefined): Promise<string> => library || pickerFolder();

/** The folder a file picker opens in on this device. */
export const pickerFolder = (): Promise<string> => getLauncherPaths().then(({ home }) => pickerStart(home), () => pickerStart(""));
