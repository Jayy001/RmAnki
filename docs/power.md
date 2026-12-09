# Idle and power (WP18)

## What can wake the app
- `Renderer::m_renderTimer`: single-shot, armed only by `scheduleRender()` after a state change or input. No periodic redraw, no animation (there is no QPropertyAnimation or cursor blink; the text caret is drawn statically).
- `CoreClient::m_pollTimer`: runs only while a sync or import is in progress; stopped otherwise.
- `PenThread`: one `poll()` on the qtfb socket (and the pen evdev). Before: timeout 50 ms, so 20 wakeups/s forever. Now: timeout -1 when no stroke update is pending, and a 1-8 ms timeout only while a dirty region waits for the 120 Hz budget.
- Core calls run on worker threads that sleep on the thread pool condition variable.

## Measured (host emulator, study screen, no input, 10 s)
Voluntary context switches summed over all threads of `entry` (`/proc/PID/task/*/status`): **0 in 10 s** (the old 50 ms poll would give about 200). Wakeups per second while idle: 0. Method: start fakeqtfb with `click:800,599;wait:16000`, read the counters at t=6 s and t=16 s.

## Bug found and fixed while measuring
With the qtfb server gone (fakeqtfb quit), the pen thread spun on `POLLHUP`: `strace -c` showed 2.7 million `poll`+`recvfrom` calls in a few minutes. `PenThread` now exits its loop on POLLHUP/POLLERR. On the device the server is xochitl; this only matters if it dies, but a spin there would drain the battery.

## Not measured
Real CPU/battery draw, panel refresh power, and whether xochitl wakes us (this is the device's cost, not ours). Measure on the tablet with `top -d 5` and a battery delta over 30 min idle on a card.
