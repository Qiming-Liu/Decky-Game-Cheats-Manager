// Linux paths as plain text.

export const folderOf = (path: string): string => path.slice(0, path.lastIndexOf("/")) || "/";
export const fileName = (path: string): string => path.slice(path.lastIndexOf("/") + 1);

/** True when `path` is `folder` itself or lies inside it. */
export const isWithin = (path: string, folder: string): boolean =>
  path === folder || path.startsWith(folder.endsWith("/") ? folder : `${folder}/`);

/** Where a file picker opens: the folder of all users' homes, or the home itself where that folder is empty (DroidDeck's is /root). */
export const pickerStart = (home: string): string => !home || /^\/(var\/)?home\//.test(home) ? "/home" : home;
