# Written in C with a directly GPU-drawn UI, no toolkit

bigscreen is written in C and draws its entire interface itself on the GPU: no Qt, no GTK/GDK, no web technologies (no Electron, webviews or HTML). This is a deliberate choice for a fast, lean, attractive 10-foot UI that we fully control; the cost is that layout, text, animation and focus navigation are ours to build. Thin platform libraries (e.g. for windowing, input and gamepads) are acceptable as long as they don't impose a widget toolkit.
