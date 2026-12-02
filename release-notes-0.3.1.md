WarpTree 0.3.1 fixes interrupted loading, selection and stale disk data.

- Stop and Esc cancel scanning/index building while retaining the previous index.
- File indexing no longer waits on a busy sort in the UI thread. Cancelled and
  outdated worker results cannot overwrite the current selection or search.
- Clicking a file synchronizes the map and the tree/files list.
- External deletions update the tree, lists, map and item count. Large batches
  refresh in the background. Free space comes from Windows, including when files
  are moved to the Recycle Bin.
- Starting a 3D orbit preserves the view and rotates around the point under the
  cursor, with stable yaw/pitch axes.

Validated with generated models, owned filesystem fixtures, cancellation of real
overlapped pipe I/O, actual application handlers and GPU readback of all views.
No user files or desktop input are used by the regression fixtures.
