The path above the map is now a row of folders. Click one to go there, use the button on the right to copy the path, or press Ctrl+L and type.

Open folders stay open after a delete or a rescan, and every map stays where you left it.

Two new things to look at. Fractal builds a Death Star out of your files, one hull plate per file, sized by its weight. The graph shows every file at once and no longer jitters: all places are worked out before it is drawn.

Fixed:

- A small drive next to big ones was lost in most views. Every drive now gets a visible place, and the sizes shown stay exact.
- After start the maps could stay zoomed into the drive that was read first. They now show all the drives until you pick something.
- Stained glass, the fractal, the city and the treemap are laid out beside the window, so it no longer freezes with 17 million files or on a PC short of memory.
- Closing the window during a delete lets the delete finish first.
- A damaged file table could hang or crash the scan. WarpTree now skips the bad records or falls back to reading folders.
- Without administrator rights, files with several names (hard links) were counted several times.
- Network folders like `\\server\share` can be read below 260 characters of path.
- A drive that disappears, or a PC short on memory, gives a message instead of a crash.
- The picture comes back after a graphics driver reset.
- Ctrl with a double click in the Files list could close the program or open another selected file.
- Switching the language in the middle of a scan could spoil the paths of one drive.
- Right click opens without waiting for the Explorer extensions installed on the PC. They load when you open the Explorer submenu.
- Bubbles: folders around you no longer vanish while zooming in, and a fast wheel keeps the point under the cursor in place.
- Columns and buttons no longer overlap in a small window.

Updates are checked against the SHA-256 published by GitHub before they are installed.

WarpTree needs a processor with AVX2 (Intel since 2013, AMD since 2015).
