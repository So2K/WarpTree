# WarpTree

Disk space analyzer for Windows. It reads the NTFS master file table straight from the disk, so a drive with a million files is indexed in under a second. Every view draws only what is visible on screen, so it stays smooth with tens of millions of files.

Ten ways to look at a drive: a classic treemap with file types, the same treemap on the whole window, nested bubbles, a sunburst, a flame graph, an L-tree where folders are branches and files are leaves, a galaxy where files orbit their folders, a stained glass window, a graph you can pull about, and a 3D city where you can drop a bomb on a file (it goes to the Recycle Bin).

![WarpTree in motion](media/warptree-preview.gif)

Full 36-second tour: [media/warptree-promo.mp4](media/warptree-promo.mp4)

![Classic](media/classic.png)

| | |
|---|---|
| ![Bubbles](media/bubbles.png) | ![Sunburst](media/sunburst.png) |
| ![3D City](media/city.png) | ![L-Tree](media/ltree.png) |
| ![Galaxy](media/galaxy.png) | ![Glass](media/glass.png) |
| ![Graph](media/graph.png) | ![Graph with emoji](media/graph-emoji.png) |

Screenshots use the built-in demo drive (`WarpTree.exe --demo`), not real files.

## Speed

Measured on one PC (NVMe drives, 32 threads):

| Drive | Items | WarpTree, MFT | WizTree 4.31 |
|---|---|---|---|
| 781 GB SSD | 1.28 million | 0.48 s | 1.42 s |
| 1.1 TB system drive | 3.43 million | 1.47 s | |
| 3.5 TB drive | 9.69 million | 4.2 s | |
| all three at once | 14.4 million | 4.9 s, first drive shown after 1.2 s | |

Frame time on 14.4 million items stays at 1 to 4 ms of CPU in most views. Glass is heavier: about 18 ms for an overview of three drives, which is some 140,000 facets. Name search over 12 million files runs on a worker thread while you type: a pass over 1.1 million names takes about 2 to 7 ms, and each further letter searches only inside the previous results.

How it gets there:

- The `$MFT` is read with 16 overlapped 4 MB requests and parsed on the same threads. Unused stretches are skipped using the `$MFT` `$BITMAP`. Large MFTs whose `$DATA` continues in extension records are followed through `$ATTRIBUTE_LIST`.
- Compressed, sparse and WOF files are counted by their real allocation; hard links appear in every folder but take space once, the way WizTree reports them.
- When a system volume refuses raw reads, the same bytes are read from `\\.\PhysicalDriveN` at the partition offset. Read only.
- The index is one flat array of 52-byte nodes with children in CSR form. Totals are summed bottom-up in one pass and children are sorted in parallel.
- Maps are drawn by the GPU as instanced quads, rings, capsules and boxes. The 3D city keeps 16-byte packed boxes on the GPU, culls them in a compute shader against the frustum and by projected size, and draws the survivors with `DrawInstancedIndirect`, three faces per box.
- Search keeps a 64-bit signature per file name (characters and character pairs). One AND rejects most files before their names are touched.
- Without administrator rights it falls back to a parallel directory walk.

## Views

- Classic: tree, file types and a cushion treemap with labels.
- Bubbles: drives, folders and folders inside folders. Wheel zooms to the cursor, double-click goes inside, Backspace goes up.
- Tiles: the treemap on the whole window.
- Sunburst: click a ring to go inside, click the centre to go up.
- Flame: rows from the top down. Wheel zooms horizontally, drag pans.
- L-Tree: branch thickness follows the size of the folder, files are clusters of leaves coloured by type. Crowns never overlap. Wheel zooms into any branch.
- Galaxy: each folder is a star, its files and subfolders orbit it. The camera follows the system you zoom into. It turns slowly and stops when the cursor is on something; the buttons on the map set the speed, P stops it.
- Graph: folders and files as dots on threads. Drag any dot and the rest follows. Double-click opens or closes a folder, hovering lights up the way to the root. Press E for emoji: pictures are strawberries, videos are bananas.
- Glass: a Voronoi treemap. The area of a pane is the size of the file, frames are folders, colour is the file type.
- 3D City: drag orbits around the point under the cursor with inertia, right or middle button pans, wheel zooms into the point, WASD/QE/RF fly. Press B to drop a bomb on the selected file.
- Search tab: files and folders by size. Search by name, several words, or `*.ext`. Folder totals are already in the index, so their size appears with the result.

Double-click a file to open it. Del sends to the Recycle Bin, Shift+Del deletes permanently in parallel threads (it never follows junctions or symlinks). The tree and the maps update right away, without a rescan. Right-click shows the Explorer menu.

Single-click selection stays in sync between the map and the tree/files list.
Shift-click or Shift plus arrow keys selects a range. Ctrl-click toggles individual
items, Ctrl+A selects the visible list, and Del operates on the selection with one
confirmation. Ctrl+C copies the selected paths.
The address bar shows the full path. Press Ctrl+L to copy or replace it, then Enter
to find it in the index or scan a new folder. Escape cancels editing.
During scanning or indexing, use Stop or Esc to cancel while keeping the previous
index. External deletions update the tree and maps automatically; drive free space
is read from Windows every few seconds and after deletion, including Recycle Bin use.

Russian and English interface (button in the toolbar).

Regression checks are in `tests/run_*_tests.bat`. They use generated models and
owned temporary files, hidden windows and GPU readback without taking input or
foreground focus. They cover cancellation, late worker results, live deletion,
selection synchronization and the 3D orbit anchor.

## Install

Download `WarpTree-x.y.z-Setup-x64.exe` from [Releases](https://github.com/So2K/WarpTree/releases) and run it. It installs for the current user (no administrator rights needed), adds Start menu and desktop shortcuts and a "WarpTree" entry to the Explorer menu of folders and drives. WarpTree asks for administrator rights when it starts, which it needs to read the MFT.

Updates: about once a day WarpTree asks GitHub for the latest release (an anonymous request, nothing about you is sent). When there is a newer one, an "Update" button appears in the toolbar; it downloads the installer, installs it silently and restarts the app. Set `enabled=0` under `[update]` in `%LOCALAPPDATA%\WarpTree\warptree.ini` to turn this off.

A portable zip with just `WarpTree.exe` is attached to every release as well.

## Build

Visual Studio 2022 C++ tools, then:

```
build.bat                         the exe only
powershell -File release.ps1      exe + installer (Inno Setup 6) + zip in build\release
```

Run it as administrator for MFT indexing. Without it, use the "Boost (MFT)" button.

Command line for tests and media (no window is shown, focus is not taken):

```
WarpTree.exe --bench D: [--walk] [--out file]         scanner benchmark
WarpTree.exe --scan D: --perf                          frame timings into perf.txt
WarpTree.exe --scan D: --uitest                        drives every view with synthetic input
WarpTree.exe --demo --lang en --view city --shot a.png --size 1600x900
WarpTree.exe --promo out.mp4 --lang en --size 1920x1080 (needs ffmpeg in PATH)
```

## На русском

WarpTree показывает, что занимает место на дисках. Он читает таблицу MFT прямо с диска: миллион файлов индексируется меньше чем за секунду. Есть десять режимов: классика с treemap и типами файлов, плитки на всё окно, пузыри, солнце, пламя, L-дерево (папки растут ветками, файлы висят листьями), галактика (файлы летают по орбитам вокруг папок), граф (узлы можно таскать мышкой, а файлы показать эмодзи), витраж (площадь стекла равна размеру файла) и 3D-город, где на файл можно сбросить бомбу (он уйдёт в корзину). Двойной клик открывает файл, Del удаляет в корзину, Shift+Del удаляет навсегда, дерево обновляется сразу. Язык переключается кнопкой RU/EN.

## License

MIT
