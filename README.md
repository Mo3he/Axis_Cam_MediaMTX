# MediaMTX ACAP for Axis Cameras

[![Release](https://img.shields.io/github/v/release/Mo3he/Axis_Cam_MediaMTX?style=flat)](https://github.com/Mo3he/Axis_Cam_MediaMTX/releases)
[![License](https://img.shields.io/github/license/Mo3he/Axis_Cam_MediaMTX?style=flat)](LICENSE)
[![CI](https://github.com/Mo3he/Axis_Cam_MediaMTX/actions/workflows/ci.yml/badge.svg)](https://github.com/Mo3he/Axis_Cam_MediaMTX/actions/workflows/ci.yml)
[![Super-Linter](https://github.com/Mo3he/Axis_Cam_MediaMTX/actions/workflows/super-linter.yml/badge.svg)](https://github.com/Mo3he/Axis_Cam_MediaMTX/actions/workflows/super-linter.yml)
[![Sponsor](https://img.shields.io/badge/Sponsor%20My%20Work-EA4AAA?style=flat&logo=github&logoColor=white)](https://github.com/sponsors/Mo3he)
[![Buy Me A Coffee](https://img.shields.io/badge/Buy%20Me%20A%20Coffee-FFDD00?style=flat&logo=buy-me-a-coffee&logoColor=black)](https://www.buymeacoffee.com/mo3he)

This ACAP packages the [MediaMTX](https://github.com/bluenviron/mediamtx)
real-time media server so it can be installed and run directly on Axis cameras,
with a built-in web interface for editing its configuration.

**[Visit the Homepage](https://axis.mohome.net/Axis_Cam_MediaMTX/)**

> **Disclaimer:** Independent, community-developed ACAP package. Not an official
> Axis product and not affiliated with, endorsed by, or supported by Axis
> Communications AB or the MediaMTX project. Use at your own risk.

## Table of Contents

- [Overview](#overview)
- [Compatibility](#compatibility)
- [Installation](#installation)
- [Configuration](#configuration)
- [Recording storage](#recording-storage)
- [Viewing live streams](#viewing-live-streams)
- [Viewing recordings](#viewing-recordings)
- [MediaMTX's own web UI](#mediamtxs-own-web-ui)
- [Ports & security](#ports--security)
- [Build from source](#build-from-source)
- [Links](#links)
- [License](#license)

## Overview

MediaMTX (formerly rtsp-simple-server) is a ready-to-use and zero-dependency
real-time media server and media proxy that allows you to publish, read, proxy,
record and play back video and audio streams. It has been conceived as a "media
router" that routes media streams from one end to the other.

- Runs MediaMTX as a non-root ACAP (no root filesystem changes required).
- **Built-in web configuration editor:** edit `mediamtx.yml` directly from the
  browser with YAML syntax highlighting, then save and restart the server to
  apply changes. No SSH or SFTP needed.
- **Cameras page:** add, change and remove Axis cameras without writing YAML. The
  cameras in `mediamtx.yml` are listed too, and can be changed there.
  Their passwords are kept apart from the configuration and never shown again.
- **All settings page:** every MediaMTX setting with its help text, default and
  a field of the right kind, so `mediamtx.yml` does not have to be edited by hand.
- **View-only access:** if you turn it on, viewer accounts get the live list, the
  recordings timeline and clip export, without the configuration.
- **Live view page:** shows the video of every camera and path in the
  configuration, also over HTTPS, with links to MediaMTX's built-in HLS and
  WebRTC players and copyable RTSP URLs.
- **Find footage by time:** the Recordings page marks the days with recordings
  and shows a timeline of the day with its gaps. Click any moment to play from
  that exact time (stitched across files), zoom in, step from part to part, and
  save a clip by start and end time as a standard MP4.
- **Recordings browser:** list recorded segments with a date/time filter, play
  or download them in the browser, delete individual segments, and see the
  storage card's disk usage.
- **Upgrade-safe configuration:** your `mediamtx.yml` is stored in the app's
  persistent `localdata` directory, so it is preserved across ACAP updates.
- **Config backup and crash-loop protection:** every save keeps a backup of the
  previous configuration (restorable with **Load backup**), and after a restart
  the editor watches the server and warns if the new configuration makes
  MediaMTX crash-loop.
- **Recording:** disabled by default and enabled per path. Before enabling it,
  choose a storage location: see [Recording storage](#recording-storage).
- Supervised process: MediaMTX is automatically relaunched if it exits.

## Compatibility

- **AXIS OS:** 11.11 through 13.
- **Architectures:** `aarch64` and `armv7hf`.

Tested on AXIS OS 11.11, 12.11 and 13.

## Installation

> **Signed packages:** Release `.eap` files are signed with the Axis ACAP
> signing service and install normally on AXIS OS 12.10 and later.
>
> **Upgrading from an earlier version?** The signing vendor changed, so
> installing over a previously installed unsigned build can fail with
> **"Couldn't install: app"** (device log: *"Vendor ID in manifest does not
> match the vendor ID of the previous version"*). To upgrade: back up your app
> configuration, **uninstall** the old version, then install the signed one.

The recommended way to install is to use the pre-built `.eap` file from the
[Releases](https://github.com/Mo3he/Axis_Cam_MediaMTX/releases) page:

1. Download the `.eap` matching your architecture (`aarch64` or `armv7hf`).
2. On the camera, go to **Apps** and click **Add app**.
3. Select the downloaded `.eap` and install.
4. Start the application.

The settings page tells when there is a newer version. For that, the browser that
shows the page (not the camera) asks GitHub for the newest release, at most once a day
and when you press *Check for updates*. GitHub then sees your browser's IP address
and the camera's address as you typed it (`Origin`, for example `http://192.168.1.50`).

## Configuration

A working default configuration is installed automatically the first time the
app runs, so the server is usable immediately.

To change the configuration, open the app (click **Open** on the Apps page) and
choose **Configuration**, or browse to `https://<device ip>/local/MediaMTX/index.html`. The
page provides a full editor for `mediamtx.yml`:

- **Reload:** reload the current configuration from the device.
- **Save:** check your changes with MediaMTX itself and write them to
  `mediamtx.yml` (the previous version is kept as a backup). If MediaMTX refuses
  the configuration, the page shows its message and nothing is saved.
- **Save & Restart:** save and restart MediaMTX to apply the changes. The page
  then watches the server for a few seconds and warns if the new configuration
  makes it crash-loop.
- **Load defaults:** load the bundled default configuration into the editor
  (not saved until you click Save).
- **Load backup:** load the configuration as it was before the last save, for
  recovering from a bad edit.
- **Show log:** view the application system log.

The configuration and the cameras are admin-access only and authenticate against
the device user pool, the same as VAPIX. Viewer accounts have pages of their own:
see [View-only access](#view-only-access).

### All settings

The **All settings** page (`https://<device ip>/local/MediaMTX/settings.html`)
has every setting of the bundled MediaMTX version: the global ones, the defaults
for all paths, and those of each path. Choose at the top which of these to
change, or type in the search box. Each setting has MediaMTX's own help text and
default. Changed ones are marked, **Only changed** lists them, and **Back to
default** undoes one.

- **Save** checks the settings with MediaMTX first and saves nothing it refuses.
  MediaMTX applies a saved change by itself, without a restart. The file as it was
  before is kept as the backup (**Load backup** on the Configuration page).
- The page writes to `mediamtx.yml`, and only to the lines of the settings you
  change. Your comments and everything else stay as they are, with one exception:
  comments inside an entry of a list (such as one user of `authInternalUsers`) are
  lost when you change that entry.
- Passwords, passphrases and tokens are never sent to the page: a saved one is
  shown as dots and stays as it is until you type a new one. This goes for
  passwords in addresses such as `rtsp://user:password@...` too. It cannot
  recognize a password inside a command (`runOn...`), and the editor on the
  Configuration page still shows the whole file.
- Settings the app needs for its own pages are marked **Managed by the app** and
  cannot be changed there: the addresses of the control API and the playback
  server and, for a camera from the Cameras page, its address and recording. The
  page links to where they are changed.
- If the file was changed elsewhere since the page was loaded, Save says so
  instead of overwriting it.
- YAML the page cannot change safely (anchors, tags, text over several lines) is
  refused with its line number. Use the editor on the Configuration page then.

### Adding cameras without YAML

The **Cameras** page (`https://<device ip>/local/MediaMTX/cameras.html`) adds
Axis cameras by address, user name and password, with a choice of video codec,
frame rate and audio. Each one becomes a path with the name you give it, for
example `rtsp://<device ip>:8554/front`. Changes take effect when MediaMTX
restarts: the page has a button for it, so you can add several cameras first.
It then shows which of them deliver video.

- Names have lowercase letters and digits only, because of how MediaMTX reads
  settings from its environment. Up to 32 cameras.
- The cameras are stored in a file of their own that only the app can read, not
  in `mediamtx.yml`, and are handed to MediaMTX when it starts. The page never
  shows a saved password. To change a camera's address or user name, type its
  password again.
- **Record** saves a camera's video to the disk chosen under **Recording
  storage** on the same page, for the number of days set there. The choice
  applies to every camera with Record on. A camera without Record is never
  recorded, whatever `record` under `pathDefaults` says.
- Turning Record off, or removing the camera, keeps what it has recorded: it can
  still be played, and is not deleted after the number of days anymore. Delete it
  on the Recordings page when you no longer need it. This does not go for a path
  you remove from `mediamtx.yml`: its recordings are deleted after
  `recordDeleteAfter` under `pathDefaults`, one day unless you change it.
- Choosing another disk leaves what is on the first one there. The Recordings page
  shows only the disk that is chosen, and recordings on the other are not deleted
  by age. Choose it again to see them.
- Other settings under `pathDefaults` apply to these cameras too.
- Cameras already written in `mediamtx.yml` go on working and are changed there.
  If both have a path of the same name, the address from the Cameras page is
  used.

### Special characters in camera passwords

The Cameras page takes any password as it is. In `mediamtx.yml`, in a `source`
URL such as `rtsp://user:password@192.168.1.50/...`, some characters in the
user name or password must be percent-encoded, or MediaMTX refuses the URL
(`'source': not a valid URL`). These work as they are: letters, digits and `- . _ ~ ! $ & ' ( ) * + , ; = : @`. Everything else must be
encoded, for example:

| Character | Write | Character | Write |
|---|---|---|---|
| `?` | `%3F` | `%` | `%25` |
| `#` | `%23` | `^` | `%5E` |
| `/` | `%2F` | space | `%20` |

The editor points out the lines that need it, and **Encode them** fixes them.
Two cases it leaves to you:

- A password that really contains a `%` followed by two hexadecimal digits, such as
  `50%25off`, looks already encoded and is not pointed out. Write its `%` as `%25`.
- Digits followed by `?`, `/` or `#`, as in `root:2024?x@host`, look like a host
  and port, and `user:p@ss/w@host` can be read in two ways as well. The editor
  points these lines out but does not change them. When the first part looks like
  an address, as in `my.name:2024?x@host`, it cannot tell and says nothing.

### Changes made through the MediaMTX Control API are not saved

MediaMTX's own Control API on port `9997` (`/v3/config/global/patch`,
`/v3/config/paths/add/...` and similar) applies changes to the **running**
server only. MediaMTX never writes them back to `mediamtx.yml`, so they are
lost the next time the server restarts or the camera reboots. This is upstream
MediaMTX behaviour, not a limitation of this package.

Use the settings page, or its `config.cgi` endpoint, for any change that has to
survive a restart:

```sh
# read the current configuration
curl -k --anyauth -u USER:PASS \
  'https://<device ip>/local/MediaMTX/config.cgi' > mediamtx.yml

# edit mediamtx.yml, then write it back (400 and the reason if MediaMTX refuses it)
curl -k --anyauth -u USER:PASS -X POST --data-binary @mediamtx.yml \
  'https://<device ip>/local/MediaMTX/config.cgi'

# apply it
curl -k --anyauth -u USER:PASS -X POST \
  'https://<device ip>/local/MediaMTX/config.cgi?action=restart'
```

The Control API remains useful for inspecting state and for temporary runtime
changes; just treat anything set there as volatile.

### Enabling a commented-out example

The bundled configuration contains ready-made examples that are commented out.
Each one is written so that **deleting the `#` character alone** leaves valid,
correctly indented YAML, because the `#` sits in a column that would otherwise
be indentation. Do not delete the space after it as well: that shifts the line
out of alignment and MediaMTX will refuse to start.

Three settings are the exception: `webrtcICEServers2`, `alwaysAvailableTracks`
and `forward`. MediaMTX rejects an empty value for these, so they ship as
`[]` and their examples cannot be switched on in place. Replace the `[]` line
with the commented block that follows it, uncommented.

## Recording storage

Recording is disabled by default, and **`recordPath` is deliberately left unset**
in the bundled configuration. There is no value that is correct on every device,
because the storage area is named after the disk that is fitted.

For cameras added on the [Cameras page](#adding-cameras-without-yaml), choose the
disk there: the page lists the ones that are mounted, and no YAML is needed. A
`recordPath` in the configuration goes before that choice. For paths written in
`mediamtx.yml`, set `recordPath` before you enable recording:

| Device | Storage area | `recordPath` |
| --- | --- | --- |
| Camera with an SD card | `SD_DISK` | `/var/spool/storage/areas/SD_DISK/root/MediaMTX/recordings/%path/%Y-%m-%d_%H-%M-%S-%f` |
| Recorder with an internal disk (AXIS S30 series and similar) | `HDD_DISK` | `/var/spool/storage/areas/HDD_DISK/root/MediaMTX/recordings/%path/%Y-%m-%d_%H-%M-%S-%f` |

Both lines are present, commented out, in the bundled configuration: delete the
`#` character from the one that matches your device. The example indentation is
already valid when uncommented this way. If neither does, the device shell
lists the mounted areas under `/var/spool/storage/areas/`.

> **Only the `root` directory is the real disk.** Everything above
> `.../<AREA>/root` belongs to `/var/spool`, which is a RAM filesystem.
> Recording there is lost on every reboot and can exhaust the device's memory.
> The giveaway is the storage figure on the Recordings page: if it reports a few
> hundred megabytes rather than the size of your card or disk, `recordPath` is
> pointing at RAM. Versions up to and including 1.20.1 shipped a default that
> did exactly this; if you are upgrading, check the line and correct it.

**When the disk is unmounted, missing or full,** recording pauses and live video
goes on. Recording starts again by itself when the disk is back or has room; your
settings are not changed. The app does this through MediaMTX's Control API. With
`api: no` or `apiEncryption: yes` it restarts MediaMTX without recording instead,
so live video stops for some seconds. In that case:

- Only the disk that the Recordings page shows is followed.
- A path in `mediamtx.yml` with its own `record: yes` is only covered when its name has
  nothing but lowercase letters and digits. Any other goes on recording: the disk cannot
  be unmounted then, and without the disk it records into memory.
  Such a path on another disk stops recording while the main disk is away, when recording
  is only switched on in `pathDefaults`.
- A full disk does not pause recording. MediaMTX tries again and again, and leaves empty files.

A `logFile` on the disk keeps it from being unmounted, whatever the Control API is set to.

### Recording format

`recordFormat: fmp4` (the default) writes `.mp4` segments and is what this
application is built around: the playback timeline, clip export and inline
playback all require it.

`recordFormat: mpegts` writes `.ts` segments. These are listed on the Recordings
page and can be downloaded and deleted, but MediaMTX's own playback server
rejects them (*"MPEG-TS format is not supported yet"*), so the timeline and clip
export are unavailable, and browsers cannot play a raw MPEG-TS file, so the
**Play** button is disabled. Use `mpegts` only if something downstream needs it;
otherwise stay on `fmp4`.

## Viewing live streams

The **Live** page (`https://<device ip>/local/MediaMTX/live.html`) shows the video
of every camera and path in the configuration. All of them that are in sight play;
one that is scrolled away, or in a browser tab nobody looks at, stops, to spare the
device. Each open page gets a stream of its own for every video that plays: ten
cameras of 3 Mbit/s take about 35 Mbit/s per open page. Many devices have a 100 Mbit/s
network port, which two such pages nearly fill. Use a lower bitrate for more viewers.

- The video comes over WebRTC, always encrypted, so it also plays when the page is
  opened over HTTPS. The browser must be able to reach UDP port `8189` of the
  device. Port 8889 is not needed for it.
- H.264 plays in every browser, H.265 only in some: the page says so when it
  cannot play. Browsers have no AAC sound over WebRTC; other sound has a button.
- There is no video on the page when `webrtc` is off or `webrtcEncryption` is on.

Under each video are links to MediaMTX's own HLS and WebRTC players and a button
that copies the RTSP URL. The players are served by MediaMTX itself on their own
ports (8888 for HLS, 8889 for WebRTC by default), so they open in a new tab; make
sure those ports are reachable from your browser.

### View-only access

This is off until an administrator turns it on, under **Viewer accounts** on the
Cameras page. It then goes for every account with viewer rights on the device, and
for the recordings of every camera. These accounts can open
`https://<device ip>/local/MediaMTX/view.html`. It has the Live page and the
recordings timeline, with playback and MP4 export by time. The configuration,
the Cameras page, the list of recorded files and deleting stay with
administrators: the device refuses them to viewer accounts.

A viewer account that opens the app's normal address, or an administrator's page, is
sent to these pages. If this is off, the page says that an administrator can turn it on.

This covers the app's pages. The streams themselves, on ports 8554, 8888 and
8889, follow MediaMTX's own users (`authInternalUsers`), which by default let
anyone who can reach the ports watch.

### Example: allow anonymous viewing of an RTSP stream

Adding the following to `mediamtx.yml`:

```yaml
paths:
  proxied:
    source: rtsp://user:password@IPAddress/axis-media/media.amp?videocodec=h264&resolution=640x480
```

makes the stream available at `rtsp://IPAddress:8554/proxied` with no
authentication.

### RTSP source transport

The bundled configuration sets `rtspTransport: tcp` for pulled RTSP sources,
where MediaMTX itself defaults to `automatic` (which prefers UDP). A camera
pulling its own sensor over `127.0.0.1` loses RTP packets over UDP, which
corrupts the H.264 stream and restarts the recorder every few seconds, leaving
recordings in short fragments. UDP does not fail outright in that situation, so
the automatic fallback to TCP never happens. Set it back to `automatic` if you
have a source that does not support TCP.

## Viewing recordings

When recording is enabled for a path, segments are written to the storage
location set by `recordPath`, which you must choose for your device: see
[Recording storage](#recording-storage). Open the **Recordings** page from the
link at the top of the other pages, or browse to
`https://<device ip>/local/MediaMTX/recordings.html`. Viewer accounts use
[`view.html`](#view-only-access).

### Finding footage

Choose a camera and a day. Days with recordings are marked in the calendar, and
**Latest** goes to the newest one. The bar below the video shows what was recorded
on that day, with the gaps:

- Click the bar to play from that time. Playback goes on across files and jumps
  over gaps. **Previous part** and **Next part** go to where recording stopped and
  started again, on other days too.
- **Zoom in** down to seconds with the buttons, or with Ctrl and the mouse wheel.
- **Save a clip:** drag on the bar, type the times, or use **Now playing** while
  you watch, then **Download MP4**. A clip cannot go over a gap, so times with
  gaps between them give one file for each part.
- **Parts of this day** lists the parts with start, end and length.

Times are those of your browser. The page says so when the device's clock is in
another time zone. Days on which the clocks change have 23 or 25 hours.

Browsers differ in which video they can play: many cannot play H.265. The page
then says so and offers the download, which players such as VLC can open. Record
in H.264 to play recordings in every browser.

The timeline is powered by the MediaMTX playback server, which the default
configuration enables on `127.0.0.1:9996` (localhost only, it is never exposed
to the network; the pages reach it through the app). If you upgraded with an
existing configuration, set these two on the Configuration page to activate it:

```yaml
playback: yes
playbackAddress: 127.0.0.1:9996
```

It finds recordings through the configuration of their camera or path. Those of a
path removed from `mediamtx.yml`, or with file names from an earlier `recordPath`
in the same folder, are under **Recorded files** but may not be on the timeline.
Recordings in another folder or on another disk are not on the page at all. Up to
five recordings can be watched or saved at the same time.

### Recorded files

At the bottom of the page, administrators have the list of files with a camera and
date/time filter; each can be played, downloaded, or deleted. `.ts` files
(`recordFormat: mpegts`) can be downloaded or deleted but not played. The page also
shows how full the disk is, and says when it is full or missing.

Your configuration is stored in the app's persistent `localdata` directory and
is kept across application upgrades. Uninstalling the ACAP removes the
configuration, but recordings on the SD card or disk stay there.

AXIS OS runs every new install of the app as a new user. The app keeps its
recordings folders group-writable for the `storage` group, which every install
belongs to, so after an uninstall and reinstall it goes on recording into the
same folder. Folders created by earlier versions of the app belong to the earlier
install's user and cannot be written: recording into them fails with
"permission denied", and the Recordings page and the settings page (after
Save & Restart) say so. Format the card from the device's storage settings, or
set `recordPath` to a new folder.

## MediaMTX's own web UI

MediaMTX 1.23.0 and later has a [web UI](https://mediamtx.org/docs/features/ui)
of its own: live streams in a grid, recordings, sessions, and a view of the
running configuration. It cannot change `mediamtx.yml`; use the app's settings
page for that. It is off by default. To turn it on:

1. On the settings page, change these three options. The last one keeps the
   debug port `9999` that `pprof` opens off the network; the UI does not need it.
   The UI also needs `api` and `playback`, which are already on.

   ```yaml
   ui: true
   pprof: true
   pprofAddress: 127.0.0.1:9999
   ```

2. Add a user for the UI at the end of the `authInternalUsers` list, with a
   password of your own. MediaMTX does not use the device's accounts.

   ```yaml
     - user: uiadmin
       pass: choose-a-password
       ips: []
       permissions:
         - action: ui
         - action: api
         - action: pprof
         - action: publish
         - action: read
         - action: playback
   ```

3. Click **Save & Restart**, then open `https://<device ip>:8050` and log in
   with that user. The certificate is self-signed, so the browser warns about it
   the first time, and once more after each update of the app.

If your configuration comes from an earlier version, it has no `ui` line yet: add
`ui: true` on a line of its own, for example just above `api:`.

The UI user can also delete recordings, disconnect clients, publish streams and
use the control API from the network, so do not give it to people who should only
watch. Live video in the UI uses WebRTC,
so UDP port `8189` must be reachable too. The app's own Live and Recordings pages
do not need any of this.

## Ports & security

These are the ports the bundled configuration actually opens on the device:

| Service | Port | Enabled by default |
|---|---|---|
| RTSP | `8554` | Yes |
| RTSPS | `8322` | No (needs `rtspEncryption`) |
| RTP / RTCP | `8000` / `8001` (UDP) | Yes |
| Multicast RTP / RTCP | `8002` / `8003` (UDP) | Yes, when a client reads by multicast |
| HLS | `8888` | Yes |
| WebRTC | `8889`, `8189` (UDP/ICE) | Yes |
| Control API | `9997` | Yes, answering only the device itself (127.0.0.1) |
| Playback | `127.0.0.1:9996` | Yes, localhost only |
| RTMP | `1935` | No |
| SRT | `8890` (UDP) | No |
| MoQ | `8892` (TCP), `8893` (UDP) | No |
| MediaMTX web UI | `8050` (HTTPS) | No (see [MediaMTX's own web UI](#mediamtxs-own-web-ui)) |
| Metrics | `9998` | No |
| pprof (debug) | `9999` | No |

MediaMTX itself enables RTMP, SRT and MoQ; this package turns them off so a
camera does not open those ports unless you ask it to. Set `rtmp`, `srt` or
`moq` to `yes` in `mediamtx.yml` if you need them.

> **Running next to go2rtc:** both apps serve RTSP on `8554` by default, so
> whichever starts second cannot open it. Move one of them, for example
> `rtspAddress: :8654` in `mediamtx.yml`.

> **Security:** firewall the media ports to trusted networks. Anyone who can
> reach them may publish and read streams (the default `any` user). The control
> API on `9997` refuses requests from other hosts (401) until you give a user
> the `api` action in `authInternalUsers`; the app's pages do not use it, so
> `api: no` is safe if you do not. The playback server is bound to localhost
> and is reached only through the authenticated `config.cgi` proxy.

Note that configuration changes made through the control API are not written to
`mediamtx.yml`: see
[Changes made through the MediaMTX Control API are not saved](#changes-made-through-the-mediamtx-control-api-are-not-saved).

## Build from source

The MediaMTX binary is **not** stored in this repository. It is downloaded from
the official [bluenviron/mediamtx](https://github.com/bluenviron/mediamtx/releases)
release and verified against its published `checksums.sha256` during the Docker
build.

The quickest way is the convenience script, which auto-detects docker/podman,
builds both architectures, and drops the `.eap` files in the repository root:

```sh
./build.sh
```

To bundle a specific MediaMTX version, set `MEDIAMTX_VERSION` (without the
leading `v`):

```sh
MEDIAMTX_VERSION=1.19.2 ./build.sh
```

Or drive the build manually. Both architectures build from the single
`Dockerfile` in the repository root; select one with the `ARCH` build argument
(`aarch64` or `armv7hf`):

```sh
docker build --build-arg ARCH=aarch64 --tag <package name> .
docker cp $(docker create <package name>):/opt/app ./build
```

The `.eap` package is created under `/opt/app` inside the image.

### Tests

Host-side unit tests cover the C code and the logic of the pages. They need a C
compiler, Ruby, Node.js and, for the list of settings, Python with PyYAML:

```sh
sh tests/run.sh
```

### The list of settings

`ci/settings-schema.py` makes `html/settings.json`, the list behind the All
settings page, during the Docker build. It reads the sources of the bundled
MediaMTX version, so the settings of a new version show up by themselves. The
build fails when a setting has a type the page has no field for, when MediaMTX's
own sources disagree, or when MediaMTX treats a setting as secret and the app
would show it.

## Links

- [Roadmap](ROADMAP.md)
- [MediaMTX](https://github.com/bluenviron/mediamtx)
- [Axis Communications](https://www.axis.com/)

## License

The packaging code in this repository is licensed under BSD 3-Clause (see
[LICENSE](LICENSE)). The bundled MediaMTX binary is MIT-licensed (aler9 /
bluenviron); see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for full
attribution and links (MediaMTX: <https://github.com/bluenviron/mediamtx>).
