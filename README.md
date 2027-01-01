> [!CAUTION]
> **ATTENTION**
>
> THIS IS AN ALPHA RELEASE OF THIS APP. IT IS NOT INTENDED FOR DAILY USE
> AT THIS TIME. I AM STILL TESTING AND CREATING THIS APP. USE AT YOUR OWN
> RISK!!!!!!
>
> ALSO, THIS WAS VIBE CODED WITH CLAUDE!

# Wayxpapr

A small wallpaper setter for **Way**land and **X**11, in the spirit of
[nitrogen](https://github.com/l3ib/nitrogen). Written in C with GTK.

- Choose a folder, browse its thumbnails, and preview a wallpaper before applying it
- Use one wallpaper everywhere, or a different one on each display
- Fill, fit, stretch, center or tile the image, or use a solid color
- Put the wallpaper back at login with one command
- Runs on GTK 3 or GTK 4, and follows your GTK theme
- Draws the wallpaper itself on Wayland, so no other wallpaper program is needed

## Where it works

| Session | Needs |
| --- | --- |
| Wayland | A compositor with the layer-shell protocol, such as niri, labwc, sway or Hyprland |
| X11 | A window manager that leaves the wallpaper to you, such as i3 or Openbox |

GNOME on Wayland doesn't support layer-shell, so Wayxpapr can't set its wallpaper.

## Install

### From source

You need a C compiler, `make`, `pkg-config`, GTK 3 or GTK 4, and the libraries for
gdk-pixbuf, Wayland, X11 and Xrandr. On Arch or CachyOS:

```sh
sudo pacman -S --needed base-devel git gtk3 libxrandr wayland
```

Then:

```sh
git clone https://github.com/biznEz7/wayxpapr.git
cd wayxpapr
make
make install
```

This installs into `~/.local`, so `~/.local/bin` must be on your `PATH`. To install for
every user instead, run `sudo make install PREFIX=/usr/local`.

To remove it, run `make uninstall` with the same `PREFIX`.

### Nix

As a flake input:

```nix
inputs.wayxpapr.url = "github:biznEz7/wayxpapr";
# then, in home.packages or environment.systemPackages:
inputs.wayxpapr.packages.${pkgs.stdenv.hostPlatform.system}.default
```

`default` uses GTK 3, and the `gtk4` package uses GTK 4.

## Use

1. Open **Wayxpapr** from your app launcher, or run `wayxpapr`.
2. Click **Browse** and choose the folder your wallpapers are in. It is remembered for
   next time. Images in subfolders aren't listed.
3. Click a thumbnail to preview it.
4. Choose how to place the image and, if you like, a background color. The color shows
   wherever the image doesn't cover the screen.
5. Click **Apply**, or double-click the thumbnail.

With more than one display, a menu at the bottom left chooses which one to change.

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

## Command line

```sh
wayxpapr                                  # open the window
wayxpapr --restore                        # put the saved wallpaper back
wayxpapr --set forest.jpg --mode fit --color '#002b36'
wayxpapr --set city.png --output DP-1     # one display only
wayxpapr --version                        # also shows which GTK it is using
```

## Config file

The window and `--set` save to `~/.config/wayxpapr/config.ini`. You can also write it
by hand:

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
wallpaper, but it and Browse tell you that they couldn't save your choice.

## Troubleshooting

**It says "Applied", but the wallpaper doesn't change.** Your desktop shell or another
program is probably drawing its own wallpaper on top. Turn that one off.

**What is `wayxpapr-bg`?** On Wayland, a wallpaper is only visible while the program
showing it runs. This small process stays in the background to do that. Applying another
wallpaper replaces it.

**The built-in renderer doesn't work on my compositor.** If
[swaybg](https://github.com/swaywm/swaybg) is installed, Wayxpapr falls back to it and
says so. To always use it, set `backend = swaybg` or pass `--backend swaybg`.

**Which GTK version is it using?** Run `wayxpapr --version`. It uses GTK 3 if support for
it was built and it is installed, and GTK 4 otherwise. `--gtk 4` overrides that once.
`make` builds support for each version it finds, so if you add one later, run
`make install` again.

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

## License

Copyright (C) 2027 biznEz7

Wayxpapr is free software: you can redistribute it and/or modify it under the terms of
the GNU General Public License as published by the Free Software Foundation, either
version 3 of the License, or (at your option) any later version.

It comes with no warranty. See [LICENSE](LICENSE) for the full text.
