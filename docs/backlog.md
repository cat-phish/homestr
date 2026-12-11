# Product backlog

Proposed work for moving HomeStr from its current simulator into a dependable
home automation app. This document describes user outcomes and implementation
direction; [ROADMAP.md](../ROADMAP.md) remains the implementation sequence and
status reference. Update the specifications before implementing changes to
behavior, APIs, or data models.

## Ratings

Size is relative effort, including specifications, implementation, and relevant
verification. It is an estimate, not a delivery commitment:

- **S** — Focused change within an existing feature.
- **M** — Several related changes, potentially across frontend and backend.
- **L** — Substantial work across layers or a new subsystem.
- **XL** — Broad work with significant dependencies or unknowns; split before
  implementation.

Importance describes the value of completing the task:

- **Critical** — Required for trustworthy access and control.
- **High** — Core functionality or reliability needed for everyday use.
- **Medium** — Improves usability or extends an already useful core.

Items are proposed work unless explicitly marked complete.

## Core tasks

### 1. Secure sign-in and session handling

**Size: L · Importance: Critical · Status: Complete**

**Delivered:** Argon2id verification, persisted 24-hour sessions, REST and
WebSocket authorization, logout revocation, administrator device guards,
frontend session validation, user attribution, and interactive administrator
password setup/reset. Verified with unit tests and a disposable MariaDB stack.

**What:** Require valid credentials and an active session to access household
data and control devices. Signing out must end that session.

**How:** Implement password hashing and verification, persisted sessions,
expiration, and logout invalidation. Resolve the signed-in user for protected
REST requests and WebSocket connections. Enforce administrator permissions for
device registration and removal. Have the frontend validate its session rather
than treating a stored token as proof of authentication. Record the acting user
in command history. Verify incorrect passwords, expired and invalidated sessions,
and unauthorized requests.

**Why:** Previously, login accepted any non-empty password for a known account,
and bearer tokens were not enforced. Reliable identity is also a prerequisite
for household isolation, device permissions, and useful activity history.

**Dependencies:** First core task; aligns with roadmap Step 1.

### 2. Preserve automation rules across restarts

**Size: M · Importance: High · Status: Complete**

**Delivered:** Household-scoped persistence for rule definitions, ordered actions,
trigger payloads, and enabled state. Startup restores saved rules; failed writes
leave the previous state intact and return an error. Verified with unit tests
and a disposable MariaDB stack, including forced transaction failures. No schema
migration is required. CI integration remains roadmap Step 3.

**What:** Keep saved routines, their actions, and their enabled or disabled state
when the hub restarts.

**How:** Add rule read/write operations to the database interface and both
implementations. Persist rule creation and enable/disable changes, and restore
rules during startup. Cover deletion when that operation is exposed. Verify a
save-and-restart flow against MariaDB as well as behavior in the in-memory store.
Close the roadmap's SQL integration-test gap alongside this work.

**Why:** Losing routines during a normal restart undermined trust and made
automation difficult to use beyond a demo. Persistence provides the foundation
for the rule editor and scheduler.

**Dependencies:** Aligns with roadmap Steps 2–3.

### 3. Create and run scheduled routines from the dashboard

**Size: XL · Importance: High · Status: Complete**

**Delivered:** A scheduler, validated five-field cron configuration, per-rule
IANA timezone handling, weekday/time inputs, and next-run display. Disabled
rules pause execution. Missed runs and nonexistent DST times are skipped;
repeated local minutes run only on the first occurrence. Durable scheduled-minute
claims prevent replay after restart. Verified with unit tests and disposable
MariaDB/browser checks, including a real minute-boundary execution.

**What:** Let a household member create a routine such as “turn off the kitchen
light every day at 22:00,” view its next run, and pause it.

**How:** Split this into scheduler support and a frontend rule editor. Add
validated schedule handling and a configured timezone, then dispatch due actions
through the existing command path. Define daylight-saving behavior, duplicate
execution prevention, and what happens when the hub misses a scheduled run.
Provide device and action selection, schedule entry, validation feedback, and
enable/disable controls. Show the next scheduled run and verify that disabled
rules do not execute.

**Why:** Scheduling turns the existing manually triggered rule engine into
useful everyday automation. A UI removes the need to construct API requests.

**Dependencies:** Secure access and rule persistence. Aligns with roadmap Steps
4 and 7. Start with one device action per routine to keep the first delivery
manageable.

### 4. Control a physical device with reliable feedback

**Size: XL · Importance: High · Status: In progress**

**Delivered:** The device manager supports hardware drivers, and the configured
Philips Hue bridge controls registered lights. Speaker controls are simulated.

**What:** Make a dashboard command affect a supported physical device, with clear
feedback when the device does not respond.

**How:** Validate the next hardware driver with the modified Echo speakers in
task 11. Update state from device reports or confirmed results, surface command
failures, and track availability. Verify success, timeout, and recovery on
physical hardware.

**Why:** Household members need to know whether commands reached the device and
whether the displayed state is current.

**Dependencies:** Secure access and integration coverage. Aligns with roadmap
Step 5; split driver infrastructure, one device integration, and health
monitoring into separate implementation tasks.

### 5. Discover and register devices from the app

**Size: L · Importance: High · Status: In progress**

**Delivered:** The admin's Add Device dialog lists and registers lights from the
configured Hue bridge.

**What:** Let an administrator find a supported device on the local network,
name it, and add it to the dashboard without using the terminal.

**How:** Test mDNS from both the home desktop and the Docker Compose backend.
If only the desktop receives advertisements, run a LAN-facing discovery helper
on the host. Start discovery with the hub and serve cached candidates with
last-seen times through the existing admin endpoint. Keep manual refresh and a
host/IP fallback. Require admin approval before registering a candidate. Use
stable protocol identities so address changes update existing devices.

**Acceptance:** Both supported speakers appear in Add Device without entering
IPs once task 11 confirms their discovery protocol. A speaker that changes
address keeps its registration. Add Hue bridge discovery and link-button pairing
as a follow-up, preserving configured bridge access and existing light IDs.

**Why:** Device setup is a basic onboarding step. A dashboard that requires
manual API calls or demo seeding is difficult for a household to adopt.

**Dependencies:** Administrator authorization and the first physical-device
integration. Aligns with roadmap Steps 5 and 7.

### 6. Show connection loss and refresh after recovery

**Size: M · Importance: High · Status: Complete**

**Delivered:** The WebSocket client reports each lost connection. The dashboard
shows a reconnecting indicator and marks every device card "May be outdated"
until the hub's `snapshot` frame (sent on every connect) refreshes devices and
routines and clears both. Deliberate closes and session rejection (4001/401) are
not reported and keep following the sign-in flow. Verified with Vitest only; no
browser or disposable-stack check has run against a real hub restart.

**What:** Tell the user when live dashboard information may be outdated, and
restore current state when the connection returns.

**How:** Expose connection status from the existing reconnecting WebSocket
client. Show a reconnecting indicator and mark displayed state as potentially
outdated. Refresh from an authoritative snapshot after reconnecting, clear the
indicator after synchronization, and handle session expiration through the
sign-in flow. Verify device changes made while the dashboard was disconnected.

**Why:** Automatic reconnection already exists, but users cannot see whether
their dashboard is receiving updates. Visible connection status prevents old
values from being mistaken for current device state.

**Dependencies:** Can begin independently; coordinate session-expiration
behavior with task 1. Fits the frontend work in roadmap Step 7.

## Further candidates

### 7. Household membership and per-device permissions

**Size: XL · Importance: Critical**

**What:** Restrict household data and device control to the appropriate members
and assigned devices.

**How:** Add household membership management and device assignments. Scope
queries, command authorization, automation actions, and WebSocket updates to
the resolved user and household. Verify that users cannot access another
household or bypass assignments through direct requests.

**Why:** The current hub uses a single hard-coded household and does not enforce
per-user device assignments. This becomes essential before supporting multiple
households or members with restricted access.

**Dependencies:** Secure sessions. Aligns with roadmap Step 6; split household
isolation and device assignment into separate tasks.

### 8. View device activity and automation outcomes

**Size: M · Importance: Medium · Status: In progress**

**Delivered:** Each device card shows its latest 20 command and rename attempts
with time, actor, and outcome. Each routine shows its ten latest runs, including
automatic runs and ordered action results. Follow-on runs record which run
caused them. An interruption during dispatch is visible after a hub restart.
The Run button still shows immediate results for the whole chain.

**Remaining:** Per-user access to activity follows the device permissions model
in item 7.

### 9. Run named scenes with one click

**Size: M · Importance: Medium · Status: In progress**

**Delivered:** Create named manual routines in the WebUI, choose supported
commands and parameters, add/remove/reorder actions, save, enable/disable, and
Run. Saved routines can be edited in the same form. Failed saves retain the
draft and pending requests prevent repeated clicks. The dashboard reports
individual command results and refreshes device states after running.

**Remaining:** Per-device access follows task 7.

**What:** Run a saved group of actions such as “Leaving home” from the dashboard.

**How:** Build on persisted manual rules and their action lists. Add creation
and execution controls, check access to each target device, and report partial
failures when some actions succeed and others fail.

**Why:** Scenes provide useful automation without requiring schedules or
device-state conditions.

**Dependencies:** Rule persistence and a rule-editing UI. Physical-device
integration makes scenes useful beyond the simulator.

### 10. Trigger routines from device state changes

**Size: L · Importance: Medium · Status: Complete**

**Delivered:** Source-device/property/typed-value controls in the WebUI, validated
API conditions, and automatic evaluation when a property enters its configured
value. No-op/failed commands and startup hydration do not fire rules. Descendant
events are queued, each rule runs once per chain, and rule/action limits bound
execution. Automation commands have RULE audit attribution and push live state
updates. Verified with unit tests and disposable MariaDB/browser checks.

**Integration follow-up:** Physical-device state ingestion uses the same change
path as drivers and monitoring are extended under task 4.

**What:** Run an action when a device enters a selected state.

**How:** Feed confirmed device-state changes into rule evaluation. Add a UI for
selecting the source device, state condition, and target action. Define whether
a trigger fires only on entering the matching state. Prevent repeated execution
and circular rule chains, and dispatch actions outside device-manager locks.
Include state changes reported by hardware, not only commands issued by HomeStr.

**Why:** State-based routines support automation that responds to what happens
in the home. Loop protection is necessary to keep interacting rules reliable.

**Dependencies:** Rule persistence, reliable state events, and a rule editor.
Aligns with roadmap Step 4.

### 11. Control modified Echo speakers running hassmic

**Size: L · Importance: High**

**What:** Add the two modified Echo speakers to HomeStr and control their
supported playback and volume features from the dashboard and routines.

**Progress:** The desktop discovered one `hassmic` Echo over mDNS, and the
HomeStr backend container reached its encrypted ESPHome API port (TCP 26053).

**How:** Connect directly from HomeStr to each Echo's advertised ESPHome
endpoint. Prototype with [`aioesphomeapi`](https://github.com/esphome/aioesphomeapi)
and use the existing device driver interface. On an already configured Echo,
reuse its existing encryption key from server-side secret storage. First list
its media-player entities and confirm that media state subscriptions coexist
with existing clients. Then implement the playback and volume commands the
installed build exposes.

**Acceptance:** From the home desktop Compose deployment, an admin can add one
Echo, play a test clip from a LAN URL reachable by the Echo, use the playback
and volume controls its firmware exposes, and see device-reported state. The
speaker reports a disconnect and recovers after reboot. Repeat with the second
speaker, verify independent control, and check that Hue lights and routines
continue to work.

**Dependencies:** Verify authenticated access to the first Echo, then build on
tasks 4 and 5.

### 12. Publish HomeStr images to Docker Hub and deploy on Unraid

**Size: L · Importance: Medium · Status: Deferred**

**What:** Install and upgrade HomeStr on the home Unraid server using versioned
images pulled from Docker Hub.

**How:** Build and publish tagged production images for the frontend, backend,
and any required discovery or speaker adapter. Provide deployment
configuration for persistent MariaDB storage, local secrets, and LAN access
for device discovery and control. Verify a fresh installation, persistent state
across an upgrade, and Hue and speaker operation on Unraid.

**Dependencies:** Verify the desktop Compose discovery and speaker workflow
first. Confirm the Unraid host architecture and network setup before packaging.

## Dashboard pins

**Done** — Pin devices and routines to jump to their controls from the dashboard.
Pins are saved per account in the current browser.

## Manual routine preview

**Done** — Preview a saved manual routine's commands in order, with parameters
and target states from the dashboard. Missing, unavailable, and potentially
outdated device states are flagged before Run.

## One-shot light timers

**Done** — Schedule a light to turn off from its device card. The hub saves one
active timer per light and runs it with the dashboard closed. The creator or an
admin can cancel before the hub claims it. The device card shows whether the
timer finished, failed, was cancelled, was missed during downtime, or has an
unknown outcome after restart.

## Sunrise and sunset routines

**Done** — Set a routine to run at sunrise or sunset, or a chosen number of
minutes before or after it. Select the weekdays of the solar event and enter
the location and timezone. The dashboard shows the event, offset, and next
run in that timezone. The hub skips dates when the event does not occur.

## Conditional routines

**Done** — Add one device-property condition to a scheduled or device-state
routine. For example, a 10 p.m. hallway routine can turn off the light only
if it is on. The hub checks its latest snapshot when the trigger matches.
History explains why a run was skipped, and the editor can replace or clear
the condition if its device is removed.

## Rooms and dashboard grouping

**Done** — Assign registered devices to household rooms, with an optional floor
label for each room. Any member can see the layout and use pinned shortcuts.
Administrators can create, edit, and delete rooms, and move devices between
them. Deleting a room returns its devices to **Unassigned** and preserves
routine references.

## Room and floor light controls

**Done** — Use **All lights off** on a room or named floor. The hub uses the
current layout, turns off each light, and records the signed-in user's action.
The dashboard reports the outcome and names any lights that failed.

## Suggested delivery order

Secure access, rule persistence, and manual routine creation are complete. The
database integration checks run locally; add them to CI next. Connection
visibility is complete, and scheduled and device-state triggers are available.
For device work, confirm the Echo protocol and validate mDNS on the desktop,
then deliver Echo control and automatic onboarding. Keep Docker Hub publishing
and Unraid deployment deferred until the desktop workflow is verified.

Complete household isolation and assignments before expanding to multiple
households or restricted members. Activity history, scenes, and state-based
triggers can follow as the core becomes dependable. This product grouping does
not replace the detailed engineering sequence in the roadmap.
