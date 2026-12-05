bigscreen for Windows
=====================

A 10-foot media browser and player for a TV. This folder is the whole
program: nothing is installed anywhere else, and it needs no admin rights.
BUILD.txt says which build this is. bigscreen is free software under the
GNU General Public License, version 3 or later (LICENSE.txt). THIRD-PARTY.txt
lists the libraries it includes; their licences are in the licenses folder.

Requirements
------------

- Windows 10 22H2 or later, 64-bit (Windows 11 works too).
- A GPU driver with OpenGL 3.3 (current NVIDIA, AMD and Intel drivers).

Where to put it
---------------

Keep this folder at %LOCALAPPDATA%\Programs\bigscreen. To update, replace
the whole folder with the new one; don't unpack the zip over the old
folder (for example Expand-Archive -Force into %LOCALAPPDATA%\Programs):
that can leave the old build's files in place, BUILD.txt included.

Releases are at https://github.com/ctcherry/bigscreen/releases, and their
files carry the version in their names. In PowerShell, set $ver to the
version you want (the release's tag without the "v") and download the zip
and SHA256SUMS with curl.exe (a browser download makes Windows ask to
"unblock" every file):

  $ver = '0.6.0'
  $rel = "https://github.com/ctcherry/bigscreen/releases/download/v$ver"
  cd $env:TEMP
  curl.exe -fLO "$rel/bigscreen-$ver-windows-x86_64.zip" -fLO "$rel/SHA256SUMS"

Quit bigscreen first. Then, in the same PowerShell window, paste this
whole block. It checks the zip, refuses while bigscreen is running,
unpacks the zip into a new, empty bigscreen-new folder, renames the old
bigscreen folder to bigscreen-old, moves the new one into its place, and
only then deletes bigscreen-old. A step that fails leaves the old install
whole:

  & {
      $ErrorActionPreference = 'Stop'
      if (-not $ver) { Write-Host 'NOT UPDATED: set $ver first (the download lines do), then paste this block again. Nothing was changed.' -ForegroundColor Red; return }
      $name = "bigscreen-$ver-windows-x86_64.zip"
      $zip = Join-Path $PWD.ProviderPath $name
      $programs = "$env:LOCALAPPDATA\Programs"
      $cur = "$programs\bigscreen"
      $new = "$programs\bigscreen-new"
      $old = "$programs\bigscreen-old"
      function Fail($msg) { Write-Host "NOT UPDATED: $msg" -ForegroundColor Red }
      function Drop($dir) { if (Test-Path -LiteralPath $dir) { Remove-Item -LiteralPath $dir -Recurse -Force } }

      # Check the zip, refuse while bigscreen runs, unpack into a fresh bigscreen-new.
      try {
          $want = ((Select-String -LiteralPath SHA256SUMS -Pattern (' ' + [regex]::Escape($name) + '$')).Line -split ' ')[0]
          $got = (Get-FileHash -Algorithm SHA256 -LiteralPath $zip -ErrorAction Stop).Hash
          if ($got -ne $want) {
              Fail 'sha256 MISMATCH: this zip is not the one SHA256SUMS names. Nothing was changed; download both files again.'
              return
          }
          'sha256 OK'
          $running = Get-Process bigscreen -ErrorAction SilentlyContinue
          if ($running) {
              Fail "bigscreen is running (process id $($running.Id -join ', ')). Quit bigscreen first, then paste this block again. Nothing was changed."
              return
          }
          if (-not (Test-Path -LiteralPath $cur) -and (Test-Path -LiteralPath $old)) {
              Rename-Item -LiteralPath $old -NewName 'bigscreen'
              "Put back $cur from an update that stopped halfway."
          }
          Drop $new
          Drop $old
          Expand-Archive -LiteralPath $zip -DestinationPath $new -ErrorAction Stop
          if (-not (Test-Path -LiteralPath "$new\bigscreen\bigscreen.exe")) { throw 'The zip holds no bigscreen\bigscreen.exe.' }
      } catch {
          $why = $_.Exception.Message
          try { Drop $new } catch { }
          Fail "$why The old install is untouched."
          return
      }

      # Move the old folder aside in one rename: it fails as a whole while a file in it is open.
      $hadOld = Test-Path -LiteralPath $cur
      if ($hadOld) {
          try { Rename-Item -LiteralPath $cur -NewName 'bigscreen-old' }
          catch {
              $why = $_.Exception.Message
              try { Drop $new } catch { }
              Fail "could not move $cur aside: $why Something still has a file in it open. Quit bigscreen, close any Explorer, PowerShell or editor window open in that folder, then paste this block again. The old install is untouched."
              return
          }
      }

      # Move the new build in; if that fails, put the old folder back.
      try { Move-Item -LiteralPath "$new\bigscreen" -Destination $cur }
      catch {
          $why = $_.Exception.Message
          $back = ''
          if ($hadOld) {
              try { Rename-Item -LiteralPath $old -NewName 'bigscreen'; $back = 'The old install is back in place.' }
              catch { $back = "The old install is in $old; paste this block again and it puts it back first." }
          }
          try { Drop $new } catch { }
          Fail "could not move the new build into place ($cur): $why $back"
          return
      }

      # Only now delete the old build.
      try { Drop $new } catch { }
      if ($hadOld) {
          try { Drop $old }
          catch { Write-Warning "The new build is installed, but $old could not be deleted fully ($($_.Exception.Message)). The next update deletes it." }
      }
      (Select-String -LiteralPath "$cur\BUILD.txt" -Pattern '^commit:').Line
      & "$cur\bigscreen.com" --version
  }

It prints "sha256 OK", then the installed BUILD.txt's commit line and
"bigscreen --version": both name the same commit. If it stops, it prints
a red line starting "NOT UPDATED:" and leaves the old install as it was:

  "set $ver first ..."            $ver isn't set in this window: run the
                                  download lines again, or set it by hand.
  "sha256 MISMATCH: ..."          the zip is damaged, doesn't go with
                                  SHA256SUMS, or $ver names another
                                  version; download both again.
  "bigscreen is running (process id 1234). Quit bigscreen first, ..."
                                  quit it (and any bigscreen command in
                                  another terminal), paste again. The
                                  block never closes bigscreen for you.
  "could not move ...\bigscreen aside: The process cannot access the
  file because it is being used by another process. ..."
                                  something else has a file or the folder
                                  open (an Explorer or PowerShell window
                                  in it, an editor); close it, paste
                                  again. The Windows part of this text
                                  can differ ("Access to the path ... is
                                  denied.").

If the window was closed while the block ran, the old install may be left
in bigscreen-old; the next paste puts it back first.

Your settings and watch state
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
  bigscreen --version   the version, commit and build type, as in BUILD.txt
  bigscreen --help      everything else

The first run writes a config template to %APPDATA%\bigscreen\config.toml.
Fill in the Sonarr and Radarr URLs and API keys, then run
"bigscreen --check" until it says the startup checks passed.

The log is %LOCALAPPDATA%\bigscreen\bigscreen.log. Check it first when
something looks wrong. Each launch logs the build first: its version, the
commit BUILD.txt names, the day it was built and the build type
("bigscreen --version" prints the same).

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
