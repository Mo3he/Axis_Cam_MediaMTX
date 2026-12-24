# Changelog

All notable changes to this project are documented here. Each version
links to its full release notes on GitHub.

The format is based on [Keep a Changelog](https://keepachangelog.com/).

## 1.23.0-2 - 2026-12-23

- Changes to the app; still upstream 1.23.0.
- **An SD card or other disk can be unmounted while MediaMTX records to it.** The app
  now lets go of the disk when AXIS OS asks for it. Before, the unmount failed, AXIS OS
  killed MediaMTX several times, and on some devices storage stopped working until a restart.
- On some devices the app refused its own pages with "cross-origin request rejected": the
  Live page stayed without a picture and settings could not be saved. Fixed.
- Without its disk, MediaMTX no longer records into the device's memory. Live video goes
  on, and recording starts again by itself when the disk is back. The settings stay as
  they are.
- **Recordings play in Firefox from any point.** When playback started between two key
  pictures, Firefox mostly stopped with "This part cannot be played", for H.264 and
  H.265. The recordings themselves were always fine.
- When a disk is full, recording pauses until there is room, without leaving empty files
  (not with the Control API off).
- If the app's web backend ever ends, it is started again.
- The Recordings page no longer shows the device's memory as disk space when the disk is
  missing.
- A restart of MediaMTX takes 20 seconds at most, also when one of its commands does
  not stop.
- An account with viewer rights that opens the app, or any of its pages, goes to the
  viewer pages (`view.html`) by itself. If view-only access is off, the page says so.
- Viewer pages: the menu shows its icons again, not gray blocks.
- The page tells when there is a newer version, with a link to it, and has a
  *Check for updates* button. The browser asks GitHub at most once a day. Not on the
  viewer pages.
- The menu can be reduced to its icons, with the button at the left of the header.
- Recordings: a file that plays from *Recorded files* is no longer covered after a minute.
- After a broken configuration was corrected, the page could still say that MediaMTX keeps
  crashing, although it ran. Fixed.
- Cameras from `mediamtx.yml`: a new host or user name needs the password again, so
  that a saved password only goes where it went before.
- Easier to read: colors of the editor, line numbers and the chosen day. Buttons that
  show only an arrow have a name for screen readers.
- After an update, the browser fetches the page's new style and script files by itself.
  Before, it could go on using the old ones, and the page looked wrong until a forced refresh.

## 1.23.0-1 - 2026-12-22

- Changes to the app; still upstream 1.23.0.
- The Live page shows the video of every camera, all at the same time, also over
  HTTPS. It needs UDP port 8189 of the device. The links to the players stay.
- **Open** on the device's Apps page now opens the Live page instead of the
  configuration editor.
- New look for every page, closer to the camera's own web pages: a menu on the left,
  and a light and a dark theme with a button to change it.
- New All settings page: every setting of the bundled MediaMTX version, global,
  for all paths and per path, with search, MediaMTX's own help text and defaults,
  a mark on what was changed and a way back. Comments in `mediamtx.yml` are kept,
  and saved passwords are not sent to the page.
- The Recordings page is made for finding footage: a calendar with the days that
  have recordings, a timeline with the gaps, zoom, steps to the previous and next
  part, and clips by start and end time. It says why a recording cannot be played,
  such as H.265 in a browser without it, and offers the download.
- Recordings of a camera that is removed, or whose Record is turned off, can still
  be played. They are kept until you delete them.
- View-only access, off by default: an administrator can let accounts with viewer
  rights open `view.html` (Cameras page, Viewer accounts) for the
  live list, the recordings timeline, playback and MP4 export. The
  configuration, the cameras, the list of files and deleting stay with
  administrators. The Live page no longer loads the configuration.
- New Cameras page: add, change and remove Axis cameras (address, login, codec,
  frame rate, audio) without writing YAML. Passwords are kept in a file only the
  app can read and are not shown again. The cameras in
  `mediamtx.yml` are listed too: change their address, login and recording, or
  remove them. Comments and all other settings in the file stay.
- The Cameras page can record a camera: choose a disk and how many days to keep,
  without setting `recordPath` in the configuration.
- Two saves within a second both take effect. MediaMTX overlooked the second one
  until the next restart.
- A configuration that is cut off while it is sent is no longer saved.
- **Encode them** leaves a URL alone whose path has an `@`, and one that can be read
  in two ways.
- Saving checks the configuration with MediaMTX first. One it refuses is not
  saved, and the page shows the reason, instead of MediaMTX failing to start.
- The editor points out user names and passwords in source URLs with characters
  that must be percent-encoded (such as `?`, `#` and `/`), and can encode them.

## 1.23.0 - 2026-12-21

- Update to upstream 1.23.0.
- MediaMTX's own web UI (new in 1.23.0) is included, off by default. It runs on
  port 8050 (HTTPS) with a MediaMTX user of its own; the README explains how to
  turn it on. The app's Live and Recordings pages stay as they are.
- New installs: the default configuration has the web UI settings and no longer
  sets options MediaMTX has deprecated. An existing configuration is not changed;
  MediaMTX logs a warning for each deprecated option it still finds there.

## 1.22.1-1 - 2026-12-06

- Changes to the app; still upstream 1.22.1.
- Recordings survive an uninstall and reinstall: AXIS OS runs each install as a new user, so the app now keeps its recordings folders group-writable for the `storage` group every install belongs to. Before, a reinstalled app could not record into the folders an earlier install made.
- A recordings folder that still cannot be written (made by an earlier version) is shown on the Recordings page and after Save & Restart, instead of only as "permission denied" in the log. The README no longer says uninstalling removes recordings.
- README: the control API answers only the device itself by default, and the app's pages do not use it.
- Declared minimum AXIS OS (`compatibleOsVersions`) lowered from 12.10.68 to 11.11, the oldest AXIS OS the app is device-tested on. AXIS OS before 12.10 ignores the field; on 10.x the settings page cannot reach the app (reverse proxies need 11.8 or later).

## 1.22.1 - 2026-12-04

- Update to upstream 1.22.1.
- Saving a configuration that is not one (an HTML error page, an empty body)
  is refused with 400 and the current configuration kept; MediaMTX could not
  start with it.

## 1.22.0 - 2026-12-02

- Update to upstream 1.22.0.

## 1.21.4 - 2026-11-16

- Update to upstream 1.21.4.

## 1.21.3 - 2026-10-26

- Update to upstream 1.21.3.

## 1.21.2 - 2026-10-09

- Update to upstream 1.21.2.

## 1.21.1 - 2026-09-21

- Update to upstream 1.21.1.

## 1.21.0 - 2026-09-06

- Update to upstream 1.21.0.

## 1.20.1 - 2026-08-22

- Update to upstream 1.20.1.
- Strip the bundled `mediamtx` binary, which upstream ships unstripped. The
  package is 16.7 MB instead of 29.0 MB.
- Fixed: the shipped `recordPath` pointed at
  `/var/spool/storage/areas/SD_DISK/MediaMTX/recordings`, which is not the SD
  card. Only `.../SD_DISK/root` is the mounted card; the level above it belongs
  to `/var/spool`, a RAM filesystem. Recordings were written to RAM, lost on
  every reboot, and consumed device memory, while the storage figure reported
  the size of the RAM disk so nothing looked wrong. The area is also named
  `HDD_DISK` rather than `SD_DISK` on recorder products, so no single default is
  correct. `recordPath` now ships unset, with both variants present as comments
  to uncomment, and the Recordings page says so instead of reporting a
  fabricated location. Existing installations keep their own configuration and
  are not modified: check the line against the new
  [Recording storage](README.md#recording-storage) section.
- Fixed: with `recordFormat: mpegts`, the Recordings page showed an empty
  archive. Only `.mp4` segments were listed, so `.ts` recordings could not be
  browsed, downloaded or deleted even though they were being written correctly.
  `.ts` segments are now listed and served as `video/mp2t`. The timeline, clip
  export and inline playback remain unavailable for them, because MediaMTX's
  playback server does not support MPEG-TS; the page now says so rather than
  showing nothing. `fmp4` is still the default and the recommended format.
- The bundled default configuration is regenerated from upstream 1.20.1. It had
  been carried forward from an older release, so it still used `runOnReady`,
  `runOnNotReady` and `runOnReadyRestart`, which MediaMTX renamed and now warns
  about on every start, and it was missing settings added since. It also
  predated the MoQ server, which meant MediaMTX enabled MoQ from its own default
  with no line in the configuration to turn it off.
- RTMP (`1935`), SRT (`8890/udp`) and MoQ (`8892`, `8893/udp`) are now disabled
  in the default configuration, so a fresh install no longer opens those ports.
  Set `rtmp`, `srt` or `moq` to `yes` to bring them back. Existing installations
  keep their own configuration and are unaffected.
- Removed the Raspberry Pi camera settings from the default configuration; that
  source type cannot exist on an Axis device.
- The `paths` section of the default configuration now carries worked examples:
  the device's own sensor, the same with an explicit codec and resolution, and a
  camera elsewhere on the network. It previously held only upstream's
  `source: rtsp://my_camera` placeholder.
- The README port table now matches what the package actually opens. It listed
  the metrics and pprof servers, which are disabled, and omitted SRT, MoQ and
  the WebRTC ICE port.
- Fixed: the commented-out examples in the default configuration could not be
  switched on the way they invited. They were written as `# recordPath: ...`,
  so deleting the `#` left one space too many, the file no longer parsed, and
  MediaMTX crash-looped with `value is not allowed in this context` and no
  indication of what was wrong. Every example is now written so that deleting
  the `#` alone produces correctly indented YAML. `webrtcICEServers2`,
  `alwaysAvailableTracks` and `forward` reject an empty value, so they keep
  their `[]` and their examples now say to replace that line instead. A test
  uncomments every example and parses the result, so the trap cannot come back.
- Fixed: pulled RTSP sources now use `rtspTransport: tcp` instead of upstream's
  `automatic`, which prefers UDP. A camera pulling its own sensor over
  `127.0.0.1` lost RTP packets, which corrupted the H.264 stream, logged
  `invalid FU-A packet` and `too many reordered frames`, and restarted the
  recorder every few seconds so recordings were split into fragments a few
  seconds long. UDP never failed outright, so the fallback to TCP never
  triggered.

## [1.19.2-Signed] - 2026-07-21 - MediaMTX 1.19.2 (Signed)

- Packages are now signed with the Axis ACAP signing service and install
  normally on AXIS OS 12.10 and later.
- Vendor updated to `moshe@mohome.net` with the registered vendor ID.
- Upgrading from an earlier unsigned version can fail with "Couldn't
  install: app" (device log: "Vendor ID in manifest does not match the
  vendor ID of the previous version"). Back up your config, uninstall the
  old version, then install this one.

## [1.19.2-5] - 2026-07-07

## [1.19.2-4] - 2026-07-03

## [1.19.2-3] - 2026-07-02

## [1.19.2-2] - 2026-07-01

## [1.19.2] - 2026-06-29

## [1.6.0] - 2024-03-21

[1.19.2-5]: https://github.com/Mo3he/Axis_Cam_MediaMTX/releases/tag/v1.19.2-5
[1.19.2-4]: https://github.com/Mo3he/Axis_Cam_MediaMTX/releases/tag/v1.19.2-4
[1.19.2-3]: https://github.com/Mo3he/Axis_Cam_MediaMTX/releases/tag/v1.19.2-3
[1.19.2-2]: https://github.com/Mo3he/Axis_Cam_MediaMTX/releases/tag/v1.19.2-2
[1.19.2]: https://github.com/Mo3he/Axis_Cam_MediaMTX/releases/tag/v1.19.2
[1.6.0]: https://github.com/Mo3he/Axis_Cam_MediaMTX/releases/tag/V1.6.0
