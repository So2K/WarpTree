New files now show up on the first scan. On drives that WarpTree reads through the physical disk, usually C:, recent changes were still in the Windows cache and a second scan was needed to see them. WarpTree now asks Windows to write the cache out first, which took up to 0.4 seconds in our tests.

Files created, resized or removed by other programs update the tree, the maps and the Files list without a rescan.

Deleting works through the queue one request at a time. The selection moves to the next item instead of jumping to the parent folder. If something cannot be deleted, the message names the file and the reason. Permanent delete now checks the disk first, so a folder that was replaced by a junction or symlink after the scan is not followed.

F5 with nothing selected rescans everything.

Known limit: if you scan a drive and also a folder on it, such as C:\ and C:\Work, live changes appear in only one of the two copies.
