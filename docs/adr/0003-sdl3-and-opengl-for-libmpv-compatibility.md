# SDL3 with OpenGL, chosen for libmpv compatibility

bigscreen uses SDL3 for windowing and input and draws its UI with OpenGL 3.3 core / GLES 3, not Vulkan or SDL_GPU. libmpv's render API can only render into OpenGL (or software), and a Vulkan render API was declined upstream, so OpenGL is the only GPU API that can show embedded mpv video without fragile GL-to-Vulkan sharing. It also keeps open the alternative of running mpv as a separate process.

## Consequences

Embedded playback uses mpv's older OpenGL renderer, so there's no HDR passthrough; HDR would require a separate mpv process (see the mpv integration ticket). Revisit if libmpv gains a Vulkan or gpu-next render API.
