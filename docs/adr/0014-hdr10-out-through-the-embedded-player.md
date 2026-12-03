# HDR10 out through the embedded player, by tagging the window's surface

bigscreen sends HDR films to the TV as HDR10 from the same embedded player (ADR 0005), not from a separate `mpv --vo=gpu-next` process. On Wayland the compositor's colour management (`wp_color_management_v1`) lets a client say what its surface holds. So bigscreen asks for a 10-bit framebuffer, has mpv's OpenGL renderer write PQ/BT.2020 (`target-trc=pq`, `target-prim=bt.2020`), and tags its window's surface as PQ/BT.2020 with the film's mastering luminance and MaxCLL/MaxFALL. KWin then puts the frames out in its HDR mode as they are.

This was checked on the dev box (KWin 6.7, Mesa, SDL 3.4) before building it:

- SDL binds `wp_color_manager_v1` only for its surface feedback (the desktop's HDR state) and never calls `get_surface`. Mesa's EGL doesn't call it either. So the surface's single colour-management object is free for bigscreen to make.
- A 10-bit (XRGB2101010) config is there.
- A 100 cd/m² PQ patch comes out of mpv's FBO as 520/1023, which is exact.

That keeps what ADR 0005 chose embedding for: one window, one key map, and bigscreen's own Playback Overlay over the film.

## What goes out

A film goes out as HDR10 when all of these hold (`src/ui/hdr_rules.c`):

- its transfer is PQ or HLG (mpv converts HLG to PQ);
- `[playback] hdr_output` is on (the default) and the title's own choice in the Playback Overlay isn't off;
- the window got 10 bits a channel and the compositor takes parametric PQ/BT.2020;
- the window's output is in HDR (Plasma's HDR switch, read through SDL);
- `[mpv]` sets neither `target-trc` nor `target-prim`.

Otherwise it goes out as before: SDR, with 2160p HDR clipped. Everything else that bigscreen draws is SDR, and the compositor places it at its SDR white.

## Consequences

- **Pixels and tag stay together.** Each frame's pixels and the surface's tag must agree, or SDR pixels under a PQ tag go out blindingly bright. The tag follows what mpv has *confirmed* it renders (the reply to the `target-trc` set), not the decision. The loop composes and tags a frame as HDR10 only then, and only while the playback screen shows video. It untags as soon as a frame isn't composed in PQ.
- **The UI is composed in PQ.** In HDR10 the UI can't be drawn straight over the video: its dims and fades multiply what is beneath, and multiplying PQ code values crushes the picture. So mpv renders into a 10-bit texture and the UI into an RGBA8 layer. One pass then lays the layer over the video as SDR would have, in gamma 2.2 relative to a 203 cd/m² reference white (BT.2408), with the UI's BT.709 colours taken into BT.2020, and encodes PQ (`src/ui/hdr_compose.c`). The cost is one full-screen pass per HDR10 frame.
- **The UI's brightness follows the desktop's SDR brightness.** The surface's description leaves the reference luminance at PQ's default, 203 cd/m². The compositor maps the content's reference white to the output's own (Plasma's SDR brightness), so the overlay and subtitles should come out as bright as the menus at any SDR brightness setting, with the film scaled with them. On linuxbox (KWin 6.8) the output's reference luminance follows the SDR brightness setting (200 at 200), so this holds there. While the output is asleep (DPMS off) KWin reports it as sRGB at 80 cd/m², HDR still enabled, so a desktop-HDR read taken then says SDR. The Player reapplies on SDL's HDR-state event, so a film started then goes to HDR10 when the output wakes.
- **The window is 10-bit on Wayland** whenever `hdr_output` is on, in menus too, because the framebuffer's format is fixed when the window is made. `--bench` on the dev laptop's UHD 630 at 1080p (2026-12-02) passes every bar with it. The grid phases' frame CPU+GPU p95 goes from about 2.3 to 3.05 ms, and the home and page phases are unchanged. Where the GPU has no 10-bit config (NVIDIA's EGL under PRIME), the window falls back to 8-bit and HDR films stay SDR.
- **Mastering primaries are assumed P3-D65.** mpv 0.42 doesn't give a file's mastering primaries, so the description assumes the usual HDR10 mastering gamut. The mastering luminance and MaxCLL/MaxFALL are the file's.
- **Dolby Vision:** the GL renderer can't reshape it. Profiles 7 and 8 play their HDR10 base layer (`vf=format:dolbyvision=no`). Profile 5 has no such layer and isn't told apart yet.
- **Windows and X11 stay SDR.** WGL has no way to say a surface holds PQ. On Windows the way to HDR would be the D3D11 render API (mpv 0.42 or later) with a DXGI HDR swap chain; that hasn't been tried.
- **mpv after 0.42** offers gpu-next through the render API (`MPV_RENDER_PARAM_RENDERER`), which is ADR 0003's revisit trigger. It would bring better tone mapping and Dolby Vision reshaping, and it changes nothing here.

## Turning the Display's HDR on (ticket 03)

With `[playback] hdr_switching = true` (off by default until it has run at the TV), an HDR film on an SDR desktop turns the Display's HDR on (KDE's `set_high_dynamic_range`, management v4 or later, on an output whose capabilities include HDR). It goes in the same configuration as the refresh-rate switch, so the TV re-locks once; on linuxbox's TV, behind its AVR, that is one blank each way (measured 2026-12-02 with `kscreen-doctor`). Plasma's calibration (peak, SDR brightness, gamut wideness) is kept across the change. Wide colour gamut is a separate switch that HDR doesn't flip; bigscreen leaves it alone and records it only to put back.

- **When.** Early, with the catalog's frame rate, when Radarr's or Sonarr's `videoDynamicRangeType` names HDR ("HDR10", "HDR10Plus", "PQ", "HLG", "DV HDR10", ...). "DV" alone (profile 5, no HDR10 base layer) and a missing field are unknown: the first frame decides from the Player's `hdr_offer`. At the first frame a mismatch is put right like a wrong catalog frame rate. If the catalog said HDR but the window can't send it (no 10-bit window, no colour management), HDR goes back off, and later plays don't turn it on early.
- **Never off.** bigscreen only turns HDR on, and puts back what it turned on: at the end of playback, for an SDR Episode that follows an HDR one in Auto-play, or when the first frame says the file isn't HDR. HDR that the Household has on stays on.
- **The overlay's HDR item doesn't change the Display mid-film.** That would retrain HDMI with audio running (ticket 52's hazard) and blank the TV. Off changes the pixels; the remembered Off means the title isn't turned on next time.
- **A longer hold.** A change that turns HDR on or off holds the start for at least `relock_delay_hdr` (8 s by default), not the rate's re-lock alone. On linuxbox the first HDR play after 5.5 s missed a few seconds of audio while the AVR re-locked; the picture was already there.
- **Crash safety:** the display-mode marker records HDR and WCG (ADR 0006's amendment). The Supervisor runs inside the sandbox, so it covers a crash of the app, not `flatpak kill`, which ends the whole sandbox: then the next start's backstop puts HDR and the rate back (checked on linuxbox 2026-12-02).

This supersedes ADR 0005's "SDR only" consequence and ADR 0003's "no HDR passthrough".
