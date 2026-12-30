# UltraNX2 Updater

Installs the [UltraNX2](https://github.com/Ultra-NX/UltraNX2) CFW on Switch 2 and reloads kaiHEN without restarting the console.
The installed UltraNX2 version is read from `/config/UltraNX2/Ver.ini`; the installed kaiHEN version is read from `/kaihen/system.json`.

This [UltraNX2 Updater](https://github.com/Ultra-NX/ultranx2-updater) is a fork of [ouncebrew/kaihen-updater](https://github.com/ouncebrew/kaihen-updater).

A fork of the [KaiHEN Updater](https://github.com/redraz/kaihen-updater) is also available, featuring a dark theme and an updated link pointing to [KaiHEN](https://github.com/SeanHeuc/kaihen), provided by SeanHeuc.

<img src="screenshots/menu.jpg" width="49%"> <img src="screenshots/done.jpg" width="49%">

## Use

Copy [`ultranx2-updater.nro`](https://github.com/Ultra-NX/ultranx2-updater/releases/latest) to `/switch/` on the SD card and open it from hbmenu.

- **Check for update:** downloads the latest `UltraNX2.zip` release and unpacks its contents to the SD card root, then reloads kaiHEN.
- **Install from release zip:** lists every zip with a complete UltraNX2/kaiHEN build on the root of the SD card, whatever its name, and marks the latest. Choose one to install, and whether to keep or delete the zip.
- **Reload kaiHEN:** use it after replacing kaiHEN's files yourself.

Needs a kaiHEN with [hot reload](https://github.com/ouncebrew/kaihen/pull/65).

Plugins stay installed, also when you go back to a kaiHEN from before [plugin folders](https://github.com/ouncebrew/kaihen/pull/73): the updater then moves them back to where that version looks for them. A plugin with `flags/manual.flag` stays in its folder, and off.

## Build

`make`, with [ounce-devkit](https://github.com/ouncebrew/ounce-devkit), `switch-libjson-c` and `switch-zlib`.
