# Embed mpv through libmpv's render API

bigscreen plays video with libmpv's OpenGL render API inside its own window, not by starting a separate `mpv` process and controlling it over JSON IPC. On linuxbox both worked and handed over cleanly, but embedding put a picture up in 75–170 ms after Enter (a separate Flatpak mpv took 490–790 ms), played the 4K Dolby Vision REMUX more smoothly at the same settings (0–7 dropped frames, against 73), and keeps one window, so focus, refresh-rate switches and the pointer stay bigscreen's business. Above all, bigscreen keeps all input during playback, so one key map, remotes and pads work the same in menus and in video, and bigscreen can draw its own playback overlay. We gave up HDR output and crash isolation for it. Measured with the wayfinder ticket "Should mpv be embedded through libmpv or run as a separate process?".

## Consequences

- SDR only: the OpenGL render path can't output HDR, so HDR sources are tone-mapped (HDR is off on the TV today). If HDR is wanted later, a separate `mpv --vo=gpu-next` process for HDR titles is the way back, and ADR 0003 kept that open.
- An mpv crash takes bigscreen down, so Resume Points are saved periodically during playback, not only on stop.
- bigscreen drives mpv's frames: while playing, it renders and calls `mpv_render_context_report_swap` on every vsync, paced as in ADR 0004 (its own frame callback on Wayland). libmpv can't measure the display, so `display-fps-override` must always equal the real refresh rate, including after a refresh-rate switch. When renders fall below the display rate, display-resample keeps the audio clock but drops and mistimes frames.
- bigscreen bundles libmpv (and its FFmpeg). The libmpv in the mpv Flatpak's runtime already worked with VA-API zero-copy decoding.
- Pointer hiding, mpv's key bindings and its on-screen controller become bigscreen's job: the controller is off and bigscreen draws its own overlay.
