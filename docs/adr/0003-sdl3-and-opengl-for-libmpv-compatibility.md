# SDL3 with OpenGL, chosen for libmpv compatibility

bigscreen uses SDL3 for windowing and input and draws its UI with OpenGL 3.3 core / GLES 3, not Vulkan or SDL_GPU. libmpv's render API can only render into OpenGL (or software), and a Vulkan render API was declined upstream, so OpenGL is the only GPU API that can show embedded mpv video without fragile GL-to-Vulkan sharing. It also keeps open the alternative of running mpv as a separate process.

## Consequences

Embedded playback uses mpv's older OpenGL renderer, so there's no HDR passthrough; HDR would require a separate mpv process (see the mpv integration ticket). Revisit if libmpv gains a Vulkan or gpu-next render API.

## Amendment: libmpv's D3D11 render API was considered and the GL UI kept (Windows port)

mpv 0.42.0 (2026-11) added a D3D11 backend to the libmpv render API. That is the "revisit" trigger above, so the Windows port looked at it in the wayfinder ticket "Choose the Windows video path". bigscreen keeps one OpenGL UI on every platform, because porting the UI to D3D11 would mean a second renderer that macOS couldn't use. Windows uses WGL GL 3.3 core. If Windows ever needs zero-copy video, the D3D11 render API can be bridged into the GL context with `WGL_NV_DX_interop2` inside the player adapter, so the UI renderer doesn't change. ANGLE was rejected: it would mean a GLES port and prebuilt DLLs we can't build.
