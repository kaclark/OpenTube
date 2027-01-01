# OpenTube

A dark, responsive video timeline that combines a PeerTube catalog with optional Invidious videos. Search both sources, visit channels, read comments and play videos in place.

[Desktop preview](docs/desktop.png) · [Mobile preview](docs/mobile.png)

## Install OpenTube

Open the site over HTTPS or on localhost. Choose **Settings → Install OpenTube** to open the browser's install prompt or see instructions. On iPhone or iPad, use **Share → Add to Home Screen** in Safari. Launch the installed app online once so it can save the interface and feed.

You can reopen OpenTube offline, browse the bundled channel catalogs, and use your bookmarks, likes and history. Visited feed tabs keep up to 50 posts from the first page per tab, subject to browser storage limits. The app saves public post metadata, including public subscription posts, on this device. Changing sources prevents a different instance's snapshot from appearing. Up to 48 recent public thumbnails are cached when the image host permits it. Some previews may be missing offline.

Playback, comments, search, live streams and fresh results need a connection. OpenTube checks for a connection while the offline banner is visible. Clearing site data removes the offline copies and the local library.

## Run with Docker Compose

Before starting, [configure the video sources](#configure-video-sources). Set `PEERTUBE_URL` in `.env` or the environment. With Docker and Compose installed, run these commands in the project directory.

```sh
docker compose up -d --build --wait
docker compose ps
```

Open [127.0.0.1:8881](http://127.0.0.1:8881). Compose publishes the port on the host loopback interface so a reverse proxy on the host can reach it. The server listens on all interfaces inside the container. Stop any native listener on the same port before starting Compose. Docker restarts the service after a crash or daemon restart unless you stop it.

- Run `docker compose logs -f web` to see server output and `docker compose down` to stop the deployment.
- After editing `.env`, run `docker compose up -d --wait` to apply the new settings. Compose passes the two public origins to the container.
- After editing source files or importing snapshots, run `docker compose up -d --build --wait`. The build compiles C and WebAssembly and copies the public assets into the runtime image.
- The optional feed credential lives in the host directory `private/`, mounted read-only. The container runs as UID and GID 1000 by default. When connecting a feed on a host with different IDs, set `OPENTUBE_UID` and `OPENTUBE_GID` in `.env` to the numeric values of `id -u` and `id -g`. The credential must belong to the server user and have mode 600.
- For an existing installation with the credential at the project root, move `.invidious-feed.json` to `private/.invidious-feed.json` before switching. Keep `private/`, `feed-cache/` and `.env` out of shared archives. Compose mounts `feed-cache/` separately for writing. It should belong to the same server user.

## Run natively

[Configure the video sources](#configure-video-sources) first. Use a C compiler, libcurl development headers and libraries, GNU Make 4.3 or newer, Emscripten with `emcc`, `curl` and `sha256sum`. On Ubuntu with those tools installed, run the following in the project directory.

```sh
make run
```

Open [127.0.0.1:8881](http://127.0.0.1:8881). Set a different listener with `make run ADDRESS=127.0.0.1:8080`. The server expects the working directory to contain `public/`. Press Ctrl+C to stop it.

The initial build downloads pinned copies of [facil.io C STL](https://github.com/facil-io/cstl) and [cJSON](https://github.com/DaveGamble/cJSON) and checks their SHA-256 digests. On Linux with only the libcurl runtime installed, Make also fetches verified curl headers. Run `make` to rebuild and reload the page after changing client code. Restart the process for server changes. `make clean` keeps the dependency cache in `.deps/`.

## Configure video sources

Copy `.env.example` to `.env` in the project root if you don’t already have one. Replace the example domains below with the public origins of your instances.

```dotenv
PEERTUBE_URL=https://peertube.example.com
INVIDIOUS_URL=https://video.example.com
```

Leave `INVIDIOUS_URL` blank for PeerTube only. Restart OpenTube and refresh your browser after editing `.env`. No rebuild is needed. You can also override the file for a single run with `PEERTUBE_URL=https://peertube.example.com make run`. The process environment takes priority over `.env`. OpenTube requires a PeerTube origin at startup. The `.env.example` file is only a template.

Use an HTTP or HTTPS origin, optionally including a port or the `/api/v1` suffix. The server exposes both origins and an optional import feature flag at `/config` so browsers can contact the instances directly. Anyone visiting the site can see those origins. Keep credentials out of these URLs and keep `.env` out of Git. The browser must be able to reach the instance and read its API across origins. For a site served over HTTPS, choose an HTTPS instance.

**Settings → Invidious feed** lets you pick another Invidious instance for this browser, switch to PeerTube only or restore the server default. The selected instance receives requests for videos and searches. Changing the local setting leaves the server configuration unchanged.

Latest and Following include videos from the Invidious popular list ordered by publication date. Trending uses the Invidious trending list. Explore includes popular videos sorted by views on the Most viewed tab. Most liked and Live now use PeerTube. The channel directory features the published collections alongside PeerTube channels when Invidious is enabled. You can open an Invidious channel directly from its posts. Matching titles with durations within two seconds are treated as mirrors in the mixed feed, with preference given to PeerTube. If one source fails, the other can still populate the feed.

Each PeerTube instance has its own local library. Invidious bookmarks, likes, follows and watch history use YouTube identifiers within that library. Saved Invidious posts are hidden while the source is off and return when it is enabled.

## Browse subscriptions

Open **Subscriptions → Videos** for the shared Invidious feed. **Load more** shows the next 30 videos from the same snapshot. Latest mixes these videos with the other sources. Individual Invidious channel pages also offer **Load more** when the instance returns a continuation.

**Subscriptions → Channels** lists all the channels followed in this browser, followed by distinct channels represented in the shared feed. **Follow** and **Following** change the local list only. Signing in as the local admin does not sync follows across devices. The feed token cannot list subscriptions without any feed entries. The link to Invidious opens the subscription manager for the account signed in there.

## Publish subscription videos from one Invidious account

This is optional and public. Anyone who opens Latest, opens Subscriptions or requests `/subscriptions` can see the selected videos and infer which channels the connected account follows. Use an account whose owner has agreed to that disclosure. Visitors’ own Following tabs remain local.

1. Configure an HTTPS Invidious origin and start OpenTube.
2. On the machine running OpenTube, run `python3 scripts/connect_feed.py` from a desktop session with `xdg-open`. Use `--port` if the server is on a different local port.
3. Sign in directly on the configured Invidious instance. Approve only [GET:feed](https://docs.invidious.io/api/authenticated-endpoints/). The browser returns to a one-time loopback callback. The helper requests 30 days of access and saves a private, origin-bound credential in `private/.invidious-feed.json`. This file must stay outside `public/` and out of source control.
4. Open **Subscriptions** after a few seconds. The server requests up to 50 pages of 100 entries, stops when the feed ends and removes duplicate videos. Only selected public video metadata is published. Notifications, credentials and private account details are excluded. The shared feed is available when using the server’s default Invidious source.

The server saves the feed in `feed-cache/videos.json` and refreshes it every 72 hours. Reloading or restarting the app reuses the saved list. The browser refresh button reads the latest cached copy. A temporary upstream failure leaves the last successful list available for up to seven days. When the initial fetch fails and no snapshot exists, the server retries after ten minutes. Disconnecting the feed or an authorization rejection stops the server from serving that snapshot.

To renew the connection, run the helper again. To stop publishing, run `python3 scripts/connect_feed.py --disconnect` and revoke the token in the Invidious token manager. Previously viewed videos may remain in visitors’ local histories and bookmarks.

## Local admin MP4 imports

Imports are disabled until configured. On the HTTPS OpenTube site, use **Settings → Sign in to OpenTube** with the local admin account. Guests can browse the feed without signing in. The public subscription connection grants no admin privileges.

The admin sees a download arrow beside the bookmark on Invidious posts. Choose **Download and publish** to save the MP4 and publish a public PeerTube copy using the host’s upload helper. Only publish material you have permission to share. The status banner shows progress and links to the upload. PeerTube may still be transcoding it. Refresh Latest after processing.

The worker checks the local session before accepting each import or status request. A secure, HttpOnly cookie keeps the session active across reloads for up to 12 hours. Signing out revokes that session. Restarting the worker ends all sessions. Closing the page or signing out leaves a running import in progress.

### Configure the host worker

The worker runs as the local user with access to the mounted drive. The web container forwards local sign-ins and import requests over a Unix socket in `private/`. Keep that directory accessible only to the operator and match the container UID to the host user. The media directory, admin password hash and PeerTube upload credentials stay outside the container.

1. Install Python 3 with scrypt support, a current yt-dlp with the MP4 preset, Node.js, FFmpeg with libx264 and ffprobe, curl and jq on the Linux host. The runtime account needs a directory on a separately mounted media drive.
2. Provide an executable `upload-video` in that directory. It must support `./upload-video public /absolute/path/to/video.mp4 "Video title"`, upload non-interactively to the intended PeerTube channel, and print only the resulting HTTPS watch URL ending in `/w/<id>`. Keep any credentials used by this helper outside the project. Each invocation creates a new PeerTube upload.
3. Set the optional import variables shown in `.env.example` in the host’s private `.env`. Use bare HTTPS origins for `OPENTUBE_ORIGIN` and `PEERTUBE_URL`, the actual mount point for `IMPORT_MOUNT` and the destination for `IMPORT_DIRECTORY`.
4. Run `python3 scripts/admin.py USERNAME` on the host and enter the password twice. This creates or replaces the single local admin in `.opentube-admin.json`, a Git-ignored file containing a salted password hash. To rotate credentials, repeat this command and run `systemctl --user restart opentube-imports` when no import is running.
5. Run `python3 scripts/install_import_worker.py` on the host to install and start the systemd user service. Run `docker compose up -d --build --wait` to deploy the web app. The HTTPS reverse proxy must forward Origin, Cookie and Set-Cookie, avoid logging request bodies and credentials, and disable caching for `/auth/login`, `/auth/logout` and `/imports`. No worker port needs to be exposed.
6. Check `systemctl --user status opentube-imports`. The worker needs the user service manager to be running. Restart it after changing the worker’s settings. To disable imports, clear `OPENTUBE_ORIGIN`, recreate the web container and stop the worker with `systemctl --user disable --now opentube-imports`.

Imports run one at a time. The worker requests up to 1080p, prefers H.264 video and AAC audio, and uses FFmpeg to convert when needed. It checks the finished file with ffprobe before placing `<video-id>.mp4` in the destination. The worker requires 16 GiB free and limits the finished MP4 to 4 GiB. It leaves the original in place after uploading. The folder is not monitored. The upload command itself starts PeerTube processing.

Receipts in `.opentube-imports/` on the media drive prevent duplicate uploads. An empty receipt marks an uncertain upload. Check PeerTube before retrying manually with the saved MP4. The worker also skips existing matching MP4 filenames, including older title-and-ID filenames.

## Published channels

The [channel directory](http://127.0.0.1:8881/#channels) includes the following public Invidious snapshots. Select **Follow** on any combination to see those uploads in Following. Each snapshot retains the source order, including Shorts and livestream entries. Playback availability depends on the upstream service.

| Channel | Entries |
| --- | ---: |
| [ESOTERICA](http://127.0.0.1:8881/#channel/esoterica) | 532 |
| [ReligionForBreakfast](http://127.0.0.1:8881/#channel/religion-for-breakfast) | 391 |
| [Let's Talk Religion](http://127.0.0.1:8881/#channel/lets-talk-religion) | 471 |
| [Centre Place Lectures](http://127.0.0.1:8881/#channel/centre-place-lectures) | 282 |

Run these commands from the project directory to refresh the three complete uploads lists while the server is running.

```sh
python3 scripts/import_lectures.py --channel UCoydhtfFSk1fZXNRnkGnneQ --slug esoterica --expected 532
python3 scripts/import_lectures.py --channel UCct9aR7HC79Cv2g-9oDOTLw --slug religion-for-breakfast --expected 391
python3 scripts/import_lectures.py --channel UC9dRb4fbJQIbQ3KHJZF_z0g --slug lets-talk-religion --expected 471
```

To add another public channel, import its uploads with a new slug, add a matching row to `catalogs` in `src/app.c` and rebuild with `docker compose up -d --build --wait` or `make` for native builds. Use the channel ID prefixed with `iv:` as its follow key so ordinary posts link to the same channel.

### Centre Place Lectures

Open [Centre Place Lectures](http://127.0.0.1:8881/#channel/centre-place-lectures) from Channels with Invidious enabled. Follow it to include the collection in Following. The channel lists 282 distinct videos in the original [playlist order](https://www.youtube.com/playlist?list=PLEnqfPnCRxLKqM_A7vmYc9xZ2xZcg-itw). Playback uses the selected Invidious instance. OpenTube stores only public catalog metadata in `public/centre-place-lectures.json`.

The catalog is a snapshot. To refresh it, run `python3 scripts/import_lectures.py` with OpenTube running. It reads the configured Invidious origin, combines overlapping API pages by position and keeps the first occurrence of each public video ID. It checks the count before replacing the snapshot. If the playlist changes, review the new count and use `--expected N` to accept it. Native servers see updates immediately. For Compose, rebuild as described above.

## Sharing a post

Select the share arrow under a video or choose **Share post** from its menu. The dialog previews the thumbnail, title, channel, runtime and a short excerpt when available. **Copy post link** copies the same OpenTube URL as the timestamp.

Public post links use `/post/<uuid>` for PeerTube or `/post/iv:<video-id>` for Invidious. OpenTube serves Open Graph and Twitter card metadata in the HTML so apps can show a rich preview without running JavaScript. Each receiving app controls its layout and caching. Old `/#post/…` links still open in a browser. Copy a fresh post link to get a preview.

Forward `/post/` and `/card/` to the OpenTube server through the reverse proxy. For HTTPS deployments, set `OPENTUBE_ORIGIN` to the public OpenTube origin for canonical URLs and local artwork. This setting also enables the admin sign-in UI on HTTPS PeerTube deployments. Without it, the server uses HTTP and the request host. The server requests public video details only from the configured instances and caches up to 64 summaries in memory for five minutes. An Invidious override in one browser does not change the server’s preview source.

When using localhost, choose **Copy public PeerTube link** or **Copy public Invidious link** to send a link to someone on another device. Email and the device share sheet use the source URL automatically on localhost. When you visit OpenTube through a shared hostname, they use the OpenTube post URL instead. The share sheet appears only in browsers that support it.

## How it works

- `src/server.c` uses facil.io 0.8 to serve the app over HTTP, including the WebAssembly MIME type.
- `src/app.c` compiles to WebAssembly. It constructs API requests, parses JSON, combines the two feeds, renders posts and manages the local library. `src/invidious.h` converts [Invidious API](https://docs.invidious.io/api/) responses into the common post format.
- `src/browser.h` binds WebAssembly to browser events, fetch, storage, DOM updates and the clipboard. Emscripten generates the JavaScript loader and bridge during the build. The browser needs JavaScript and WebAssembly enabled.
- The browser contacts the selected instances directly for public data. The server alone fetches the optional account feed. Invidious posts play through the instance’s embedded player. Compatible complete files play with native video controls. Adaptive streams, live video and unsupported formats use PeerTube’s own player, which runs its own JavaScript.
- Follows, likes, bookmarks and the last 100 played videos live in this browser’s local storage. They do not modify a PeerTube account. Settings lets you pause or clear watch history. Comments are read-only.
- The artwork in `public/maven.webp` is a generated illustration used for the blank Project Maven thumbnail. The override checks both the video UUID and preview filename. `public/night.svg` supplies the instance artwork and a fallback avatar. Inter is bundled locally under the SIL Open Font License.

Start a video and select **Theatre mode** in the upper-right corner of the player to fill the browser window while keeping your tabs and desktop accessible. Use the **×** in the same corner to return to the feed. When OpenTube has keyboard focus, `T` toggles theatre mode and `Esc` exits it.

Press `/` for search, `H` for Home, `E` for Explore, `B` for Bookmarks and Escape to close a dialog.

## Build and deployment

Edit `src/index.html` for the page template. Run `make` to publish the generated `public/index.html` and matching versioned JavaScript, WebAssembly and CSS files. The build keeps older versions until `make clean` so a cached page can still fetch its matching files. Serve OpenTube at the root of its origin. Refresh HTML on deployment and exclude `/sw.js`, `/config` and `/subscriptions` from proxy caches. The service worker installs a versioned shell and checks the matching JavaScript and WebAssembly before activating. Video streams and API responses bypass the service worker cache.

## Browser check

With OpenTube running, Node.js and Playwright with Chromium installed, run `node tests/smoke.cjs`. For a global Playwright install use `NODE_PATH=$(npm root -g) node tests/smoke.cjs`. Set `OPENTUBE_URL` to test a different listener.

The smoke test exercises the live catalog, browser-local actions, playback, search and mobile navigation in a temporary browser context. It needs a reachable instance with a playable video in the first listed channel.

After `make`, run `python3 tests/config.py` to verify configuration handling and `python3 tests/previews.py` to check link cards against a local test provider. With the app running, `node tests/invidious.cjs` tests mixed feeds, duplicate removal, source selection and outages against simulated API responses.

Run `node tests/subscriptions.cjs` to test shared videos, channel pagination, local follows and the mobile layout. Run `python3 tests/subscription-cache.py` after building the native server to check cache timing, outages and disconnection.

Run `node tests/startup.cjs` to verify that the page can recover from a failed WebAssembly download and reload with matching assets.

Run `node tests/pwa.cjs` to check installability, an offline reload, bookmarks, offline channel browsing and recovery with the live instances. This test requires a populated Latest feed.

Run `python3 tests/imports.py` with the native server built to test the download and publication workflow using generated media, a temporary admin and a stand-in uploader. Run `node tests/import-ui.cjs` with OpenTube running for simulated sign-in and admin controls. Neither test publishes to a live instance.
