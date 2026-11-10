# Embed mpv through libmpv's render API

bigscreen plays video with libmpv's OpenGL render API inside its own window, not by starting a separate `mpv` process and controlling it over JSON IPC. On linuxbox both worked and handed over cleanly, but embedding put a picture up in 75–170 ms after Enter (a separate Flatpak mpv took 490–790 ms), played the 4K Dolby Vision REMUX more smoothly at the same settings (0–7 dropped frames, against 73), and keeps one window, so focus, refresh-rate switches and the pointer stay bigscreen's business. Above all, bigscreen keeps all input during playback, so one key map, remotes and pads work the same in menus and in video, and bigscreen can draw its own playback overlay. We gave up HDR output and crash isolation for it. Measured with the wayfinder ticket "Should mpv be embedded through libmpv or run as a separate process?".

## Consequences

- SDR only: the OpenGL render path can't output HDR, so HDR sources are tone-mapped (HDR is off on the TV today). If HDR is wanted later, a separate `mpv --vo=gpu-next` process for HDR titles is the way back, and ADR 0003 kept that open.
- An mpv crash takes bigscreen down, so Resume Points are saved periodically during playback, not only on stop.
- bigscreen drives mpv's frames: while playing, it renders and calls `mpv_render_context_report_swap` on every vsync, paced as in ADR 0004 (its own frame callback on Wayland). libmpv can't measure the display, so `display-fps-override` must always equal the real refresh rate, including after a refresh-rate switch. When renders fall below the display rate, display-resample keeps the audio clock but drops and mistimes frames.
- bigscreen bundles libmpv (and its FFmpeg). The libmpv in the mpv Flatpak's runtime already worked with VA-API zero-copy decoding.
- Pointer hiding, mpv's key bindings and its on-screen controller become bigscreen's job: the controller is off and bigscreen draws its own overlay.

## Amendment: mpv can't be stopped during a blocked read

Checked in ticket 21 on the dev box, with a FUSE file whose reads block (a stand-in for a hung CIFS mount), using libmpv 2.5. While a read is blocked in the kernel, an async `stop` returns at once, but the file never ends, a new `loadfile` on that handle never starts, and `mpv_terminate_destroy` blocks until the read returns. The client API stays responsive throughout. So the adapter treats a handle as stuck when `stop`'s end-file hasn't arrived within 2 s. The next Play leaves the stuck handle (and its render context) behind and starts a fresh mpv, and quitting skips the blocking destroy. The UI never blocks, and Back always works. The one limit is outside userspace: the process can't finish exiting while a thread is still in the kernel read. On linuxbox's `soft` mount that's up to about 180 s, until the read fails with EIO. The display is put back before that (the app restores it in-process), but the supervisor, and with it the single-instance lock, waits for the exit. Ticket 28 handles that.

## Amendment: GL UI everywhere, hwdec chosen per platform (Windows port)

Decided in the wayfinder ticket "Choose the Windows video path". Embedding through the OpenGL render API holds on every platform. Only the hardware decoder changes, and it becomes a per-platform default instead of a hardcoded `vaapi`:

- **Linux:** `vaapi`, zero-copy into GL, as before.
- **Windows:** `d3d11va-copy`, the same choice Jellyfin Media Player ships. Plain WGL has no zero-copy d3d11va interop in mpv, so every decoded frame goes from the GPU to RAM and back: about 25 MB per 4K 10-bit frame, which is about 0.6 GB/s each way at 24 fps. It works on every GPU vendor and keeps 10-bit. The cost doesn't shrink on a 1080p display, because mpv scales after the copy. So a 4K HEVC 10-bit file on a 1080p TV is the case that has to be measured on real hardware.
- **macOS:** `videotoolbox`, zero-copy through CGL (IINA's model).

If the copy proves too slow on Windows, two fixes would be tried in order, both inside the player adapter: first a GPU downscale before the copy (for example `d3d11vpp` scaling, not yet verified under the GL render API), then the D3D11 render API (mpv 0.42 or later) shared into GL with `WGL_NV_DX_interop2`, checked at runtime with a fallback to copy. HDR is still out. On Windows too, the way back to HDR is a separate `mpv --vo=gpu-next` process.
