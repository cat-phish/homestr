# Local devices sprint plan

The four-day school demo runs on the desktop Docker Compose stack. The demo
should remove and rediscover a Philips Hue bridge, restore light control,
then play a local audio file on a modified Echo Dot 2 and demonstrate volume,
mute, pause, resume, and stop. Simple voice control for a Hue light is a
stretch goal. Work on the feature branch `feat/local-device-integration`
after publishing this plan.

## Day 1 — Prove Echo playback

- Use the verified direct, encrypted ESPHome connection to the Dot 2. Mount
  its existing API key as a read-only Compose secret. Keep the key file
  outside the repository and exclude its value from logs and browser responses.
- Prototype with the existing API client and confirm an actual audio clip
  plays before integrating controls. Serve a short, licensed demo clip from
  a speaker-reachable LAN URL. Verify supported formats, URL handling, and
  actual pause, resume, and stop behavior on the installed firmware.
- Route the speaker through the existing backend device driver interface.
  Keep any protocol adapter internal to Compose. Use the device-reported
  playback, volume, and mute state where available. Report unsupported
  commands or connection failures to the UI.
- Exit check: the physical Dot 2 plays the clip and each required command
  has a verified outcome or a documented firmware blocker.

### Day 1 desktop setup and results

Use the Echo Compose override with a local, ignored `.env.local` file.
Set the host to the Dot's LAN address and use a desktop LAN URL for the clip.

```dotenv
HOMESTR_ECHO_HOST=192.168.1.50
HOMESTR_ECHO_PORT=26053
HOMESTR_ECHO_CLIP_URL=http://192.168.1.20:5173/audio/homestr-demo.wav
HOMESTR_ECHO_KEY_FILE=/absolute/path/outside/the/repo/echo-dot-2.key
```

The key file should contain the existing ESPHome encryption key and have mode
`0600`. On an SELinux-enforcing desktop, label the dedicated file with
`chcon -t container_file_t /absolute/path/to/echo-dot-2.key` so the read-only
Compose secret is readable inside the adapter.

```sh
docker compose --env-file .env --env-file .env.local \
  -f docker-compose.yml -f docker-compose.echo.yml up -d --build
```

Use the existing authenticated `POST /api/v1/devices` route to register a
`speaker` with the configured address and `"metadata":{"driver":"esphome"}`.
Send `connect` to `POST /api/v1/devices/<id>/commands` to read the current
state, then `play` to start the bundled clip. Send `setVolume` with an integer
`params.level` from 0 to 100. `stop`, `pause`, `resume`, `mute`, and `unmute`
take no parameters. The adapter refreshes state for these requests. It uses
the device's reported playback, volume, and mute values.

Desktop check on 2026-12-08, Echo Dot 2 `echo-dot-2-84d87d`,
ESPHome version `2025.5.0`, native API `1.15`.

| Check | Result |
| --- | --- |
| Encrypted connection | Direct connection with the existing key over TCP 26053. |
| Play | Operator heard the bundled 12-second chime. The Dot reported `PLAYING` and returned to `IDLE` at the end. A plain LAN HTTP URL and the same WAV URL with a query string both started playback. |
| Audio format | The device advertises mono 48 kHz, 16-bit PCM WAV. MP3 reached `PLAYING` in a short probe. FLAC returned to idle early. The demo uses WAV. The original synthesized clip is distributed under the repository license. |
| Volume | The Dot reported the requested 20% volume. The check restored the original 80% volume. |
| Stop | Stopped an active stream and returned to `IDLE` before the clip ended. |
| Pause and resume | Firmware omits both capabilities. Direct commands during playback left the state at `PLAYING`. HomeStr reports these commands as unsupported. |
| Mute and unmute | Firmware advertises mute, but the Dot continued playing through a three-second mute test and kept reporting `muted: false`. HomeStr reports that mute was unconfirmed. The already-unmuted state is confirmed. |

The same controls were exercised through HomeStr's authenticated REST API
using a temporary in-memory household. Stopping the adapter returned a
connection error and set the speaker status to `ERROR`.

## Day 2 — Speaker controls in the app

- Put shared playback and volume controls on the device card and a dedicated
  Speakers page. Include a **Play test sound** action for the bundled clip.
  Include offline status and disable commands while the speaker is unavailable.
- Persist the Dot 2 registration with stable device identity and a manual
  IP/host fallback. Reconnect after a restart and refresh state on reconnect.
  Reflect physical button changes when the API reports them.
- Add automated coverage for command routing, state updates, and connection
  failures. Check playback and controls on the real speaker from both views.
- Exit check: a demo operator can add the Dot 2 by IP and complete the audio
  demo from the UI.

### Day 2 desktop setup and results

Sign in as an admin and open **Speakers**, then choose **Add Speaker**. Enter
the IP address or hostname configured as `HOMESTR_ECHO_HOST`. The same form
is available under **Devices** → **Scan for devices**. The hub verifies the speaker
before saving the registration and derives its ID from the speaker's hardware
address. The card and Speakers page share the same controls and state.

Desktop browser check on 2026-12-08 used the physical Dot 2 and a temporary
in-memory household. Adding by IP, playing the bundled sound from both views,
setting volume, and stopping playback succeeded. When the adapter stopped,
the card went offline and disabled playback. Starting the adapter restored
the controls using fresh state from the Dot. A volume change sent directly
through the ESPHome adapter appeared in the browser. The physical buttons
still need an operator check. Automated tests cover persisted identity,
state refresh after reloading a household, registration retry, command failures,
and live volume updates while a command is in flight. The final verification
passed 180 backend and 82 frontend tests. A second browser run confirmed that
the physical Dot played from both views, accepted volume and stop commands,
and reported a volume change made outside the browser.

The firmware reports that pause and resume are unavailable, so both controls
are disabled. It advertises mute, but the browser showed the Dot's
unconfirmed mute result during playback. The check restored the original
speaker volume.

## Day 3 — Scan and rediscover Hue

- Add an admin **Scan for devices** action with scan progress, empty results,
  and errors. List nearby Hue bridges and compatible Echo advertisements.
  Verify discovery from the Compose stack and use host-side discovery if
  container multicast is unavailable. The Dot 2 previously failed to appear
  in mDNS but worked by IP, so keep manual entry available.
- Identify bridges and speakers by stable protocol identifiers, deduplicate
  scan results, and require admin confirmation to add a device.
- Support removing a Hue bridge registration in HomeStr, rescanning, and
  authorizing it again with the bridge link button. Preserve stable light
  references so rediscovering the same bridge restores control without
  duplicating lights or orphaning routines. Verify the existing configured
  bridge path and regular Hue light commands.
- Add automated checks for duplicate results and remove/re-add behavior.
  Exit check: remove and rediscover the physical Hue bridge through the
  admin UI and turn a light on and off afterward.

### Day 3 desktop setup and results

On the Linux desktop, add the discovery override to the Compose stack. It
runs mDNS and Hue SSDP on the host network and shares results with the hub
through a read-only mount. Start the base and discovery overrides together.
Include the Echo override and local environment file when using the Dot 2.

```sh
docker compose --env-file .env --env-file .env.local \
  -f docker-compose.yml -f docker-compose.echo.yml \
  -f docker-compose.discovery.yml up -d --build
```

Sign in as an admin and choose **Devices → Scan for devices**. Select **Add**
beside the Hue bridge, press its physical link button, and select
**Authorize**. The hub imports dimmable lights that report a stable Hue ID.
To rediscover the bridge, remove its bridge card and scan again. The existing
light cards show offline until the bridge is authorized again. Their names,
device IDs, and routine references carry over, including when the bridge
reports a different light number. The **Add an Echo by address** form remains
available. An advertised Echo can be added when it matches the configured
adapter address and port.

The environment-configured `HUE_BRIDGE_URL` and `HUE_USERNAME` path still
lists and controls lights from the configured bridge. When the endpoint
reports its bridge ID, it can also be selected for link-button authorization.

Desktop verification on 2026-12-08 found physical Echo Dot 2 and Dot 3
advertisements through the Compose discovery service. No physical Hue bridge
advertised on the desktop LAN or was configured in the running stack.
An isolated MariaDB Compose stack with a Hue HTTP fixture passed the browser
flow for configured lights, bridge removal, rediscovery, reauthorization,
and on/off control. The fixture reassigned the light number at each pairing.
The app kept one light card and the original routine still turned that light
on. After restarting the hub with the configured Hue URL disabled, the
browser also found and reauthorized the fixture through mDNS alone. The
physical Hue link-button and light-control check remains open.

## Day 4 — Rehearse and decide on voice

- Run the backend and frontend checks, then rehearse on desktop Compose.
  Verify the Hue remove/scan/add sequence, Dot 2 add and playback, all required
  speaker controls, and offline/reconnect behavior. Record hardware results
  and any open issues for the team.
- If the core demo passes and time remains, try push-to-talk from the
  HomeStr UI to turn a named Hue light on or off. Send recognized commands
  through the existing authorized light-control path and show feedback.
  Verify microphone access and speech recognition in the demo browser
  before committing to the feature. Echo microphone and wake-word support
  can follow separately.
- If time runs short, prioritize a working Hue rediscovery and Dot 2 playback
  demo. Keep unfinished features visible in the sprint notes.

### Day 4 desktop rehearsal

On 2026-12-08, all 183 backend tests and all 83 frontend tests passed.
The backend passed the clang-format 16 check. The frontend passed ESLint,
Prettier, TypeScript, and its production build. The rehearsal used Chromium
and a separate MariaDB Compose project with the Echo and LAN discovery
overrides.

| Check | Result |
| --- | --- |
| Hue discovery and control | The LAN scan found two physical Echos and no physical Hue bridge. An mDNS-advertised Hue fixture passed initial authorization, removal, rediscovery, reauthorization, and light on/off. The bridge and light kept their IDs as the fixture changed the light number, and an existing routine still controlled the light. |
| Dot 2 registration and playback | Added the physical Dot 2 by address. It reported playback and stop from both the Devices card and the Speakers page. It reported the requested volume and the check restored the original setting. Day 1 confirmed the clip was audible. |
| Pause, resume, and mute | The Dot rejected pause and resume as unsupported, and both controls were disabled in the browser. It advertised mute but failed to confirm it during playback. An unmute request confirmed the existing unmuted state. |
| Offline and recovery | Stopping the rehearsal adapter put the speaker offline and disabled playback. Starting it restored the controls automatically. The registration kept the same ID after a hub restart. |

For the physical demo, start the desktop stack with both overrides as shown
in Day 3. In **Devices**, remove the Hue bridge registration, then scan,
select the bridge, press its link button, and authorize it again. Check
that the original light card and routine still work. In **Speakers**, add
the Dot 2 by address if needed. Play the test sound, adjust volume, and stop.
Repeat playback from **Devices**. On the demo stack, stop and start only
`echo-adapter` to show the offline state and automatic recovery.

The physical Hue link-button and light-control check is still open. The
Echo's pause, resume, and mute limitations remain firmware issues, and the
physical volume buttons still need an operator check. Push-to-talk is deferred
until the core demo is verified on physical Hue hardware.

## Deferred

Second speaker, EQ, light ring, user-uploaded audio, Docker Hub publishing,
and Unraid deployment. Concurrent control with another controller is optional
for this demo.
