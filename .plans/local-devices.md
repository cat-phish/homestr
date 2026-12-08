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

## Deferred

Second speaker, EQ, light ring, user-uploaded audio, Docker Hub publishing,
and Unraid deployment. Concurrent control with another controller is optional
for this demo.
