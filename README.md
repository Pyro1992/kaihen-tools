# kaiHEN Tools

**Experimental** Ultrahand overlay for the **Nintendo Switch 2** that starts, stops and
restarts [kaiHEN](https://github.com/ouncebrew/kaihen)'s plugins, with a switch for USB MTP
([sys-haze](https://github.com/ppkantorski/sys-haze)) and a fix for
[SeedSwap](https://github.com/Hinoaaaaaf212/SeedSwap) games after a kaiHEN hot reload.

> **Experimental:** there is no official Ultrahand release for Switch 2 yet. You need a
> self-built Ultrahand / nx-ovlloader from the `nx2-develop` branches and a kaiHEN with
> plugin actions (the plugin rework). Things can change or break with every kaiHEN or
> Ultrahand update. Use at your own risk.

Made by Pyro1992 together with Claude (Anthropic). The UI is in German.

## What it does

- **USB:** **MTP (sys-haze)** on / off. With it off, the console disappears from the PC;
  with it on, it comes back. Shown only if sys-haze is installed.
- **Plugins:** every plugin in `sdmc:/kaihen/plugins/` with its state (`läuft` / `aus`,
  refreshed every second). **A** turns it on or off, **Y** restarts it (for example after
  copying a new build of it to the SD card).
  - **nx-ovlloader** (formerly ovll, it runs this overlay) can only be restarted, with Y. The overlay
    closes, kaiHEN starts the loader again and Ultrahand comes back.
  - **seedswap-sig** (SeedSwap's signature plugin) is never restarted, see below.
- **Alle Plugins neu starten:** restarts every running plugin, nx-ovlloader last. This is the
  plugin part of a hot reboot, enough after updating a plugin.
- A short notification tells how each action went (with the error code if it failed).

### SeedSwap games after a kaiHEN hot reload

After kaiHEN's hot reload (the reload app in the homebrew menu) SeedSwap's `seedswap-sig`
plugin runs again but has no handle to FS's process, so it can't patch the signature
checks and **every SeedSwap game crashes at launch**. The SeedSwap app hands it the handle
when it is opened; kaiHEN Tools does the same **when the overlay opens**: it asks
`seedswap-sig` for its state and, if the handle is missing, gets FS's process from kaiHEN
and hands it over. The notification **"SeedSwap-Signatur wieder aktiv"** confirms it.

So after a hot reload: open Ultrahand, open kaiHEN Tools once, then play.

Restarting `seedswap-sig` a second time in the same boot breaks it until the console
is fully restarted (handing the handle over again does not help then), so kaiHEN Tools
never restarts it and leaves it out of "Alle Plugins neu starten".

### What it can't do

**kaiHEN itself can't be hot reloaded from an overlay.** Overlays run inside nx-ovlloader,
which is a kaiHEN plugin, and kaiHEN refuses a reload asked by a plugin (the reload ends
every plugin and needs an application to hand over to). Use the hot reload app in the
homebrew menu for that; the overlay shows a hint.

## What you need

- A Switch 2 running **kaiHEN** with plugin actions and the plugin folder layout
  (`sdmc:/kaihen/plugins/<name>/<name>.nso`), for example a build of
  [ppkantorski/kaihen](https://github.com/ppkantorski/kaihen) `main-sean-attach_fps`
  (tested with e4975e1).
- **Ultrahand for Switch 2**: [nx-ovlloader](https://github.com/ppkantorski/nx-ovlloader)
  and [Ultrahand](https://github.com/ppkantorski/Ultrahand-Overlay) from their `nx2-develop`
  branches, nx-ovlloader installed as the kaiHEN plugin `nx-ovlloader`.
- Optional: [sys-haze](https://github.com/ppkantorski/sys-haze) as a kaiHEN plugin for the
  MTP switch; [SeedSwap](https://github.com/Hinoaaaaaf212/SeedSwap) for the hot reload fix.
- For the kaiHEN hot reload itself: a kaiHEN whose `sdmc:/kaihen/system.json` has
  `"hen_reload": 1` and the hot reload app.

## Install

1. Copy `kaihen-tools.ovl` to `sdmc:/switch/.overlays/`.
2. Open Ultrahand with its combo and start **kaiHEN Tools**.

## Build

You need [devkitPro](https://devkitpro.org/wiki/Getting_Started) with devkitA64 and libnx,
the Switch 2 devkit [ounce-devkit](https://github.com/ouncebrew/ounce-devkit) (`libounce`)
and libkaihen (`make -C libkaihen install` in a kaiHEN checkout).

```sh
git clone --recursive https://github.com/Pyro1992/kaihen-tools.git
cd kaihen-tools
export DEVKITPRO=/opt/devkitpro
make ounce          # -> kaihen-tools.ovl
```

`lib/libultrahand` is a submodule on
[ppkantorski/libultrahand](https://github.com/ppkantorski/libultrahand) `nx2-develop`
(f750aa6, the commit it was tested with).

The overlay runs in nx-ovlloader's process, which kaiHEN starts with a restricted syscall
list (0x01-0x29, 0x34-0x35, 0x40-0x45, 0x51-0x52). Check a changed build:

```sh
$DEVKITPRO/devkitA64/bin/aarch64-none-elf-objdump -d kaihen-tools.elf | grep -oE 'svc\s+#0x[0-9a-f]+' | sort -u
```

(`svcUnknown80` from libnx shows up but is never called.)

## Credits

- **[ppkantorski](https://github.com/ppkantorski):** Ultrahand, libultrahand and
  nx-ovlloader for Switch 2, sys-haze, the plugin folder layout and plugin loading in
  kaiHEN.
- **[Malev0](https://github.com/Malev0):** kaiHEN's hot reload and plugin reload, and the
  hot reload app.
- **[Hinoaaaaaf212](https://github.com/Hinoaaaaaf212):** SeedSwap and its `seedswap-sig`
  plugin; kaiHEN Tools uses its plugin commands (`GET_STATUS`, `GIVE_FS_PROCESS`) the way
  the SeedSwap app does.
- **The kaiHEN developers** ([ouncebrew/kaihen](https://github.com/ouncebrew/kaihen):
  kurumuz, ppkantorski, Eren Doğan, souldbminerr, Malev0, Hinoaaaaaf212, Azkali Manad and
  everyone else): kaiHEN, its plugin actions and libkaihen.
- **[WerWolv](https://github.com/WerWolv):** libtesla, the base of libultrahand.

## License

GPL-2.0, as libultrahand (see [LICENSE](LICENSE)). libultrahand's `libultra` is under
CC-BY-4.0 (see its own `SUB_LICENSE`).
