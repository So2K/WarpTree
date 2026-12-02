WarpTree 0.3.2 fixes file selection on the visual maps.

Windows sends WM_CAPTURECHANGED synchronously when the mouse capture is released.
The application previously released capture before dispatching the click, so the
capture-loss handler cleared the gesture before the file could be selected.
Release now happens after selection is processed. Unexpected capture loss during
a gesture still cancels it.

Regression coverage includes every map, actual application message handling, GPU
readback of the selected bubble and a real Win32 capture-order check on an isolated
desktop that is never switched into view. The tests do not take host mouse capture.
