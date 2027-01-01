# Wayxpapr

A small replacement for nitrogen that works on X11 and Wayland, written in C. It
uses GTK 3 if it is installed and GTK 4 if not, and follows your GTK theme settings.

## Install

Arch / CachyOS:

```sh
sudo pacman -S --needed base-devel gtk3 gtk4 libxrandr wayland
make
make install          # into ~/.local; or: sudo make install PREFIX=/usr/local
```

`~/.local/bin` must be on your `PATH`.

### Which GTK it uses

Wayxpapr decides each time it starts: GTK 3 if it is installed, otherwise GTK 4.
`wayxpapr --version` shows the choice, and `--gtk 4` overrides it once.

`make` builds support for each GTK version it finds, so you only need one of the
two. If you add the other later, run `make install` again to pick it up.

NixOS, as a flake input:

```nix
inputs.wayxpapr.url = "path:/path/to/wayxpapr";
# then, in home.packages or environment.systemPackages:
inputs.wayxpapr.packages.${pkgs.stdenv.hostPlatform.system}.default
```

A Nix package carries its own GTK, so there the choice is made by the package:
`default` uses GTK 3, and `gtk4` uses GTK 4.

## Restore at login

Add one line to your window manager's config:

| Config | Line |
| --- | --- |
| niri `config.kdl` | `spawn-at-startup "wayxpapr" "--restore"` |
| labwc `autostart` | `wayxpapr --restore &` |
| sway / i3 `config` | `exec wayxpapr --restore` |
| Hyprland `hyprland.conf` | `exec-once = wayxpapr --restore` |
| Openbox `autostart` | `wayxpapr --restore &` |
| `~/.xinitrc` | `wayxpapr --restore` |

If that config can't find the command, use its full path.

## Config file

Apply writes `~/.config/wayxpapr/config.ini`. You can also write it by hand:

```ini
[settings]
folder = /home/me/Pictures/Wallpapers
backend = auto

[output:*]
file = ~/Pictures/Wallpapers/forest.jpg
mode = fill
color = #002b36

[output:DP-1]
file = ~/Pictures/Wallpapers/city.png
mode = fit
color = #000000
```

- `folder` is the one the window lists. Browse sets it; Wayxpapr never looks for one
  itself.
- `*` means every display without a section of its own.
- `mode` is `fill`, `fit`, `stretch`, `center`, `tile` or `solid`.
- `backend` is `auto`, `x11`, `wayland` or `swaybg`. `auto` picks by session.

If Home Manager manages this file it is read-only: Apply still changes the
wallpaper, but tells you it couldn't save it.

## Command line

```sh
wayxpapr                                  # open the window
wayxpapr --restore                        # put the saved wallpaper back
wayxpapr --set forest.jpg --mode fit --color '#002b36'
wayxpapr --set city.png --output DP-1     # one display only
wayxpapr --version                        # also shows which GTK it is using
```

## Good to know

- On Wayland, Wayxpapr draws the wallpaper itself. A small process named
  `wayxpapr-bg` stays running to show it; applying another one replaces it.
- That needs a compositor with the layer-shell protocol (niri, labwc, sway,
  Hyprland). GNOME doesn't have it.
- If the built-in renderer fails and `swaybg` is installed, Wayxpapr uses that
  instead and says so. `backend = swaybg` or `--backend swaybg` always uses it.
- If your desktop shell or another program already draws a wallpaper, turn that
  off, or it may cover this one.

## Source

- `src/main.c`: command line
- `src/window.c`: the window; GTK 3 and 4 differences are in its first section
- `src/toolkit.c`: picks GTK 3 or 4 at startup
- `src/config.c`: the config file
- `src/draw.c`: scaling and placing images
- `src/x11.c`: setting the wallpaper on X11
- `src/wayland.c`: starting and replacing the wallpaper process on Wayland
- `src/background.c`: that process, the built-in renderer
- `src/layer-shell.c`: the Wayland protocols it uses
