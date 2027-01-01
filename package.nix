{
  lib,
  stdenv,
  pkg-config,
  wrapGAppsHook3,
  wrapGAppsHook4,
  gtk3,
  gtk4,
  gdk-pixbuf,
  xorg ? null,
  libx11 ? xorg.libX11,
  libxrandr ? xorg.libXrandr,
  wayland,
  gtkVersion ? 3,
}:

stdenv.mkDerivation {
  pname = "wayxpapr";
  version = "0.4.0";
  src = ./.;

  nativeBuildInputs = [
    pkg-config
    (if gtkVersion == 3 then wrapGAppsHook3 else wrapGAppsHook4)
  ];
  buildInputs = [
    (if gtkVersion == 3 then gtk3 else gtk4)
    gdk-pixbuf
    libx11
    libxrandr
    wayland
  ];

  makeFlags = [
    "GTK_VERSIONS=${toString gtkVersion}"
    "PREFIX=${placeholder "out"}"
  ];

  meta = {
    description = "GTK wallpaper setter for X11 and Wayland";
    license = lib.licenses.gpl3Plus;
    platforms = lib.platforms.linux;
    mainProgram = "wayxpapr";
  };
}
