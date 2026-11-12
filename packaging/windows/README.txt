bigscreen for Windows
=====================

A 10-foot media browser and player for a TV. This folder is the whole
program: nothing is installed anywhere else, and it needs no admin rights.
BUILD.txt says which build this is.

Requirements
------------

- Windows 10 22H2 or later, 64-bit (Windows 11 works too).
- A GPU driver that installs the Vulkan loader (vulkan-1.dll in
  C:\Windows\System32). bigscreen draws with OpenGL, but the bundled
  video library, libmpv-2.dll, links vulkan-1.dll, so Windows won't start
  bigscreen.exe without it and names the missing file. Current NVIDIA, AMD
  and Intel drivers install it; if it's missing, install or update the GPU
  driver.

Where to put it
---------------

Keep this folder at %LOCALAPPDATA%\Programs\bigscreen. To update, close
bigscreen and replace the whole folder with the new one: unpack the new zip
into a new, empty folder, delete the old bigscreen folder, then move the new
one into its place. Don't unpack the zip over the old folder (for example
Expand-Archive -Force into %LOCALAPPDATA%\Programs): that can leave the old
build's files in place, BUILD.txt included. In PowerShell, in the folder
that holds the zip, paste this whole block (if it stops with an error, close
whatever has a file open and paste it again):

  & {
      $ErrorActionPreference = 'Stop'
      $programs = "$env:LOCALAPPDATA\Programs"
      $new = "$programs\bigscreen-new"
      if (Test-Path $new) { Remove-Item -Recurse -Force $new }
      Expand-Archive bigscreen-windows-x86_64.zip $new
      if (Test-Path "$programs\bigscreen") { Remove-Item -Recurse -Force "$programs\bigscreen" }
      Move-Item "$new\bigscreen" "$programs\bigscreen"
      Remove-Item $new
      Get-Content "$programs\bigscreen\BUILD.txt"
      & "$programs\bigscreen\bigscreen.com" --version
  }

The last two lines name the same commit. Your settings and watch state
live elsewhere and are kept:

  config     %APPDATA%\bigscreen\config.toml
  state      %LOCALAPPDATA%\bigscreen\ (state.db, bigscreen.log)
  cache      %LOCALAPPDATA%\bigscreen\cache\

Running it
----------

Double-click bigscreen.exe, or make a shortcut to it:

- Start menu: right-click bigscreen.exe, choose "Pin to Start".
- Desktop: right-click bigscreen.exe, choose "Send to" > "Desktop (create
  shortcut)".

From a command prompt or PowerShell, run "bigscreen" in this folder (or add
the folder to your PATH). That runs bigscreen.com, which shows the output:

  bigscreen --check     checks the config and the sources; changes nothing
  bigscreen paths       helps write the [[path_map]] rules
  bigscreen keys        shows what each key or remote button does
  bigscreen --version   the version and commit, as in BUILD.txt
  bigscreen --help      everything else

The first run writes a config template to %APPDATA%\bigscreen\config.toml.
Fill in the Sonarr and Radarr URLs and API keys, then run
"bigscreen --check" until it says the startup checks passed.

The log is %LOCALAPPDATA%\bigscreen\bigscreen.log. Check it first when
something looks wrong. Each launch logs the build first: its version, the
commit BUILD.txt names and the day it was built ("bigscreen --version"
prints the same).

Films on a network share
------------------------

bigscreen reads ahead into memory while it plays, 500 MiB by default, so
a slow moment on the share (\\server\share\...) doesn't stall the
picture. To change it, set cache_mb under [playback] in config.toml
(0-4096; 0 leaves it to mpv, which reads only about a second ahead from
a share). Each Play logs the cache settings in use on a "cache:" line.

Taking a screenshot
-------------------

bigscreen runs as a borderless fullscreen window, which Windows may show
directly ("independent flip"), skipping the desktop compositor. PrintScreen,
Win+Shift+S and other tools that copy the desktop can then capture a stale
frame (black, a spinner, or an older screen). A windowed bigscreen (F, or
fullscreen = false under [ui]) captures normally. Not yet checked on the
living-room PC, but these should work: Xbox Game Bar (Win+G, or
Win+Alt+PrtScn), or OBS Studio with a Window Capture source set to the
"Windows 10 (1903 and up)" capture method. For an exact frame, start
bigscreen from a terminal with BIGSCREEN_SCREENSHOT=C:\shot.png set: it
saves its own picture and exits (BIGSCREEN_SCREENSHOT_DELAY_MS=3000 waits
3 s first).

Accent colour
-------------

The focus ring, progress bars and the Play button are amber. To use
another colour, add this to config.toml (teal here):

  [ui]
  accent = "#3CC8C8"

Write it as "#RRGGBB", "RRGGBB" or [red, green, blue] with each 0-255.
Labels on the Play button turn light when the colour is dark. Leave it
out for the amber ("#FFBD5C"). "bigscreen --check" warns about a value
it can't read, and bigscreen then uses the amber.
