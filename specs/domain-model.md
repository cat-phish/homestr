# HomeStr Domain Model Specification

Source of truth for the class model. The MariaDB schema
(`database/init.sql`), the C++ headers (`backend/include/homestr/`) and the
TypeScript transport types (`frontend/src/types/index.ts`) all derive from this
document; change it first.

---

## 1. Entities & Inheritance

### User & Admin

- **User**:
  - Attributes: `id: UUID`, `name: string`, `email: string`,
    `password_hash: string`, `role: enum('user', 'admin')`
  - Operations: `authenticate()`, `login()`, `logout()`, `getDashboard()`,
    `controlDevice(deviceId, command)`, `createRule(ruleConfig)`
- **Admin** (Specialization of User):
  - Operations: `addDevice(deviceConfig)`, `removeDevice(deviceId)`,
    `addUser(email, password, role)`, `removeUser(userId)`

> **Implementation note.** The UML specialisation is collapsed into the `role`
> discriminator in both the schema (`users.role`) and C++ (`User::isAdmin()`).
> The two classes differ only in which operations are permitted, so a subclass
> would add a hierarchy without adding state. Authorisation is enforced in the
> controllers; the admin-only endpoints are marked `403` in
> `specs/api-spec.yaml`.

### Authentication and sessions

- Passwords are hashed with libsodium Argon2id; hashes never appear in responses.
- A session contains a SHA-256 token hash, user ID, and absolute expiry. Tokens
  contain 32 random bytes encoded as hex and expire after 24 hours; only their
  hashes are persisted. Expired or revoked tokens cannot authenticate.
- All `/api/v1` routes except `/auth/login` and `/auth/register` require a
  session. `/healthz` and CORS preflight remain public. Device registration,
  removal, and discovery require the administrator role. Direct commands record
  the resolved user ID.
- `POST /auth/register` is open self-service sign-up. It creates a `users` row
  with `role='user'` and a `household_members` row with `member_role='member'`
  for the household the hub loaded, in one transaction, then signs the account
  in. A registered account therefore shares the household's devices, rooms and
  routines with the seeded administrator, has no administrator rights, and is
  otherwise unrelated to that account. The name is trimmed (1–100 characters),
  the email is trimmed and lower-cased (at most 255 bytes, unique ignoring
  case, so a duplicate is `409`), and the password is 8–1024 bytes. The
  password is hashed with Argon2id before it reaches the database.
- `GET /auth/me` validates the session and returns the current user. Logout
  deletes the current session and closes its WebSocket connections.
- `PATCH /auth/me` edits the signed-in user's name, email and password, and
  `DELETE /auth/me` deletes the account; the WebUI exposes both on a Profile
  page. Changing the email or password, or deleting, re-checks the current
  password. A password change updates the hash and revokes every session of the
  user in one transaction, after which the hub issues the caller a fresh
  session. Deletion removes the `users` row; its sessions and household
  membership cascade, routines it owned keep existing (`owner_user_id` becomes
  `NULL`), and audit rows keep the actor ID without a name. The seeded
  administrator (`role='admin'`) can neither change its email nor be deleted
  through the API, so the hub cannot be left without a recoverable admin.
- Browser WebSockets offer `homestr` and `bearer.<token>` subprotocols. The server
  selects only `homestr`; credentials never enter URLs. Non-browser clients may
  use the Authorization header. Validate before sending any snapshot, before
  each push/message, and every second while idle; close invalid sessions with
  code 4001. Tokens are never echoed or logged.
- The frontend validates a stored token before showing the dashboard. A protected
  REST 401 or a WebSocket 4001 clears authentication and returns to sign-in.
- `homestr_server --set-admin-password` interactively sets the seeded admin's
  password (8–1024 bytes), also on existing databases, and revokes that user's
  sessions. There is no shipped default password; unconfigured accounts cannot
  sign in. The command does not start the HTTP server.
- Database operations serialize access to each shared connection. Password
  updates and session revocation are atomic. Session issuance checks that the
  stored password hash still matches the verified hash, so an in-flight login
  cannot bypass a password reset.

### Device Hierarchy

- **SmartDevice** (abstract base):
  - Attributes: `id: UUID`, `name: string`, `ipAddress: string`,
    `status: enum('ONLINE', 'OFFLINE', 'ERROR')`, `powerOn: bool`
  - Operations: `turnOn()`, `turnOff()`, `getStatus()`, `getIp()`, and the pure
    virtual `type()` discriminator, so only a concrete subclass can be
    instantiated.
  - Invariant: every command fails while `status != ONLINE`. Commands return
    `false` rather than throwing, so the caller can record the failed attempt.
  - Every concrete subclass serialises its own state by extending the object
    returned by `SmartDevice::toJson()`.
- **Light** (Extends SmartDevice):
  - Attributes: `brightness: int (0-100)`, `color: string (#RRGGBB)`
  - Operations: `setBrightness(level: int)` (clamps to range),
    `setColor(hex: string)` (rejects a malformed value, leaving the colour
    unchanged)
- **SmartSpeaker** (Extends SmartDevice):
  - Attributes: `connected: bool`, `volume: int (0-100)`,
    `playbackState: enum('PLAYING', 'PAUSED', 'STOPPED')`, `currentTrack: string`
  - Operations: `connect()`, `play(track?)`, `pause()`, `setVolume(level: int)`
  - Invariant: transport commands require `connected == true`; `turnOff()`
    drops the connection and stops playback.
- **GenericDevice** (Extends SmartDevice):
  - The concrete stand-in for `device_type = 'generic'`: power on/off only, no
    added attributes. It exists because `SmartDevice` is abstract.

Persistence uses class-table inheritance: `devices` holds the base attributes,
`device_light` and `device_speaker` hold the subclass attributes keyed 1:1 on
`devices.id`. `devices.device_type` is the discriminator used to rebuild the
right C++ subclass (`DeviceManager::materialise`).

### Device drivers

A `DeviceDriver` is the transport to one physical device. `devices.metadata`
names it: `{"driver": "hue", "lightId": "3"}`. A device with no driver (or one
that cannot be configured) stays simulated, as every device was before drivers
existed. `metadata` never holds credentials; those come from the environment.

- **Ordering**: the driver is called before the model changes, so the model
  only records state the device confirmed. A command the driver rejects
  (invalid params, unsupported) changes nothing. A transport or device-side
  failure sets `status = ERROR` and persists it; a later successful send sets
  `ONLINE`. For a driver-backed device the stored status therefore reflects the
  last contact, not a value typed at registration.
- **Audit**: the `device_events` row is written either way, as for simulated
  devices.
- **`hue`** (Philips Hue API v1 over plain HTTP; a real bridge or diyHue):
  - Config: `HUE_BRIDGE_URL`, `HUE_USERNAME` (the bridge whitelist key, a
    credential — never logged). Applies to `light` devices only.
  - `PUT /api/<username>/lights/<lightId>/state`, 2 s timeouts.
  - `turnOn` sends the full model state `{"on":true,"bri","xy"}`; `turnOff`
    sends `{"on":false}`.
  - `setBrightness` maps 0-100 onto `bri` 1-254; `setColor` converts `#RRGGBB`
    to CIE `xy`. With `metadata.color == false` (a dimmable white bulb) `xy`
    is never sent and `setColor` is rejected. Missing `color` means true. Hue rejects both while a light is off, so while off they are
    recorded in the model only and delivered by the next `turnOn`.
  - The bridge reports errors as HTTP 200 with `[{"error":{...}}]`; any error
    element is a failure.

### Households

- **Household**:
  - Attributes: `id: UUID`, `name: string`
  - Relations: many-to-many with `User` through `household_members`
    (`member_role: enum('owner','member')`); one-to-many with `SmartDevice`
    (`devices.household_id`, `NULL` while a device is discovered but not yet
    registered)

### Rooms

- Each room belongs to the household loaded by the hub. A room has a stable ID,
  a name, and an optional floor label. Names and floor labels are trimmed and
  limited to 100 characters. Rooms may share a name.
- A registered device has at most one room in the same household. Existing
  devices start unassigned. Room deletion clears the assignment and preserves
  the device registration, activity, and routine references.
- All household members can view the layout. The administrator can create,
  edit, and delete rooms and assign or unassign devices. Labels belong to HomeStr.
- Dashboard snapshots include rooms and their device IDs. The WebUI groups
  rooms by their floor label, puts unlabeled rooms under **No floor**, and puts
  devices with no room under **Unassigned**. Pinned shortcuts still point to
  the device cards.
- Any household member can use **All lights off** in a room or across all
  rooms with the same named floor. The hub reads membership when it receives
  the request and sends an individual command for each registered light.
  The usual device activity records the signed-in user and the outcome.
  The dashboard shows the name and error of each light that failed.

### Aggregates & System Control

- **HomeStr** (central controller):
  - Owns the `Database` and the `DeviceManager`, holds the loaded
    `AutomationRule` list
  - Operations: `start(householdId)`, `handleEvent(event)`, `dashboard()`,
    `addRule(rule)`, `setRuleEnabled(ruleId, enabled)`, `removeRule(ruleId)`
- **DeviceManager**:
  - Maintains `devices: List<SmartDevice>`
  - Operations: `discover()`, `registerDevice(SmartDevice)`,
    `unregisterDevice(UUID)`, `findById(UUID)`, `loadHousehold(UUID)`,
    `sendCommand(deviceId, command, params, actorId)`, `snapshot()`
  - Thread-safe: the HTTP handlers, the WebSocket broadcaster and the automation
    engine all call it concurrently.
- **Database**:
  - Abstract persistence boundary. `MariaDbDatabase` uses MariaDB
    Connector/C++; `InMemoryDatabase` backs the unit tests.
  - Operations: `connect()`, `findUserByEmail(email)`,
    `listDevices(householdId)`, `findDevice(id)`, `saveDevice(record)`,
    `deleteDevice(id)`, `listRules(householdId)`, `saveRule(record)`,
    `deleteRule(householdId, id)`, `recordEvent(...)`, `updatePasswordHash(email, hash)`, `createUser(user, householdId)`,
    `updateUser(user, revokeSessions)`, `deleteUser(id)`,
    `saveSession(record)`, `findSessionUser(tokenHash, now)`, `deleteSession(tokenHash)`
- **AutomationRule**:
  - Attributes: `id: UUID`, `name: string`, `enabled: bool`,
    `triggerType: enum('SCHEDULE','DEVICE_STATE','MANUAL')`,
    `trigger: json`, `condition: RuleCondition?`, `actions: List<RuleAction>`
  - Operations: `evaluate(event)`, `execute()`, `enable()`, `disable()`
  - Invariant: a disabled rule never matches and `execute()` yields no actions.
- **RuleAction**: `deviceId: UUID`, `command: string`, `params: json`,
  `delaySeconds: int`, ordered by `automation_actions.sequence_no`.
  `delaySeconds` (0–3,600, default 0, stored in `automation_actions.delay_seconds`)
  is how long to wait before the action runs, counted from when the previous
  action ran, or from the start of the run for the first action. See "Delayed
  actions".
- **RuleCondition**: `deviceId: UUID`, `attribute: string`, and typed `equals`,
  using the same device properties and value types as device-state triggers.
  Only scheduled and device-state routines can have a condition.

---

## 2. Workflows

### Device discovery

1. An admin calls `GET /devices/discover` (the WebUI "Add Device" dialog).
2. `DeviceManager::discover()` asks each configured discovery source for
   candidates, outside the manager lock, then drops any that are already
   registered: same `id`, or same `metadata.driver` and `metadata.lightId` (so a
   light registered by hand under another id is not offered twice).
3. Candidates are not persisted. Registration posts a candidate back unchanged
   apart from its name, including its `metadata`, so the registered device gets
   its driver.
4. With no source configured, discovery returns an empty list. A source that
   fails (bridge unreachable, bad username) is logged and contributes nothing.

Sources:

- **Hue bridge** (when `HUE_BRIDGE_URL` and `HUE_USERNAME` are set):
  `GET /api/<username>/lights`. Each light with a brightness (`state.bri`)
  becomes a `light` candidate; on/off-only units such as Hue smart plugs are
  skipped until a driver supports them.
  - `id`: a deterministic UUID-shaped value from the light's `uniqueid`, so a
    rescan offers the same id.
  - `ipAddress`: the bridge host. `status`: `ONLINE` if `state.reachable`,
    otherwise `OFFLINE`. `attributes.brightness`: `state.bri` scaled to 0-100.
  - `metadata`: `{"driver":"hue","lightId":"<bridge id>","color":<bool>}`;
    `color` is true when the light reports `state.xy`.

### Device registration

1. An admin posts the candidate to `POST /devices` with a `householdId`.
2. `DeviceManager::registerDevice()` rejects an id that is already registered (`409`),
   otherwise writes `devices` plus the matching subtype row and materialises the
   C++ object.
3. The device appears in the next dashboard payload and WebSocket snapshot.

### Device renaming and removal

Admin-only, from the device card in the WebUI.

- **Names belong to HomeStr.** A name is copied from discovery once, at
  registration; renaming in a vendor app (the Hue app) does not change it.
  `PATCH /devices/{id}` trims the name and requires 1-100 characters. It
  persists the name (keeping `metadata`, so the driver survives), audits a
  `rename` event, and pushes a `device_state` frame. A failed write leaves the
  old name in place (`503`).
- **Removal** (`DELETE /devices/{id}`) deletes the device; the schema cascades
  its audit events and every `automation_actions` row that targets it. The hub
  drops the same actions from its in-memory routines, so a routine keeps running
  with its remaining actions, and pushes a `snapshot` so every dashboard drops
  the card. A `DEVICE_STATE` trigger on the removed device stays saved but can
  never fire. The WebUI asks for confirmation first.

### Command dispatch

1. A user posts to `POST /devices/{id}/commands`.
2. `DeviceManager::sendCommand()` resolves the device, applies the command to
   the live object, then — outside the lock — persists the new state and appends
   a `device_events` row. The audit row is written whether or not the command
   succeeded.
   For a driver-backed device the driver is called first (see "Device
   drivers").
3. On success the controller broadcasts a `device_state` WebSocket frame, so
   every open WebUI reflects the change without polling.

### One-shot light timers

- A household member can schedule a registered light to turn off in 1–86,400
  seconds. The hub stores the latest timer per light in `light_timers`, including
  its unique ID, household, creator ID, UTC deadline, and status. The deadline
  is calculated by the hub and stored in Unix seconds. Starting a new timer
  replaces the latest terminal outcome. Removing the light deletes its timer.
- `PENDING` and `CLAIMED` timers prevent another timer from being created for the
  same light. The creator or an admin can cancel a pending timer by ID, changing
  it to `CANCELLED`. A cancellation that races the claim succeeds only if it
  changes the stored status first.
- Each scheduler tick transitions a due timer from `PENDING` to `CLAIMED` before
  calling the existing `turnOff` command as the system. It records `SUCCEEDED`
  or `FAILED` after dispatch. On startup the hub marks pending deadlines at or
  before recovery time as `MISSED` and remaining claims as `UNKNOWN`. Neither is
  dispatched. Future pending timers still run with the dashboard closed.
- Dashboard snapshots carry the latest timer per light, including outcomes.
  The WebUI derives its countdown from the saved deadline and refreshes timer
  state from the next snapshot on reconnect.

### Routines in the WebUI

- Create a routine with a trimmed name (1–100 characters), client UUID, and at
  least one ordered action. Supported triggers are manual, scheduled, and device
  state. Existing command selection, parameters, action ordering, validation,
  pending-request protection, and draft retention on save errors apply to all.
- Scheduled routines select a local time, one or more weekdays, and an IANA
  timezone (initially the browser timezone). The form emits a five-field cron
  expression and `timezone`. The dashboard shows the next run in that timezone.
- Device-state routines select a registered source device, a supported property,
  and the value it must become. Supported UI properties are power, light
  brightness/color, speaker connection/volume/playback state. Values retain their
  JSON types; invalid/missing selections block saving.
- Manual routines retain Run controls. All types can be enabled/disabled. Save,
  toggle, and automatic execution refresh rule metadata for connected dashboards.
- Saved manual routines can be previewed even when disabled. The preview lists
  saved actions in order with their commands and parameters. It shows each
  target's state from the dashboard and flags missing or unavailable targets and
  potentially outdated state during reconnect. The state can change before Run.
  Opening and closing the preview sends no requests and creates no activity.
- Edit a saved routine using its current definition. Saving keeps its ID,
  enabled state, and last scheduled run claim. The scheduler recalculates its
  next run. A failed write keeps the previous routine and the open form.
- The routine form offers three schedule types: a fixed local time on chosen
  weekdays (the browser's timezone by default), sunrise or sunset, and a timer.
  A timer is "once, after" or "repeat every" a number of minutes, hours or days.
  The routine list shows a timer's setting, its next run in the viewer's local
  time (or "Timer finished" for a completed `once` timer), and a **Restart
  timer** button on enabled timers.
- A manual run shows each attempted command and its result beside Run, including
  commands from follow-on rules. If the chain limit interrupts execution, the
  view says that some actions were skipped.
- Each device card can show its latest 100 audit entries, newest first. The list
  is a scrolling area tall enough for 10 entries; older ones are reached by
  scrolling it. It shows when a
  command or rename was attempted, its result, and whether a user, a routine, or
  the system initiated it. Names come from current user and rule records when
  available. Command parameters stay in storage.
- Holding Enter on a focused button or form field does not repeat its action:
  the WebUI ignores keyboard auto-repeat (`keydown` with `repeat` set) for
  buttons, summaries, links and single-line inputs, so a held key runs a routine,
  sends a command or submits a form once. Mouse and touch already click once.

### Dashboard connection status

- The WebSocket client reconnects with backoff and reports each loss of the live
  connection to its caller. Closing on purpose (unmount) and session rejection
  (code 4001, REST 401) are not reported; those follow the sign-in flow.
- While the first connection is being established the dashboard shows the REST
  payload as current. After a loss, the dashboard shows a `role="status"`
  reconnecting indicator and marks every device card as potentially outdated
  (`data-stale`, visible "May be outdated" text). Controls stay available.
- Recovery is the `snapshot` frame the hub sends on every connect. It replaces the
  displayed devices and routines, so changes made while disconnected appear, and it
  clears the indicator and the outdated marks. An open socket without a snapshot
  does not count as recovered.

### Automatic trigger execution

- Clock schedules use five numeric cron fields: minute, hour, day-of-month, month,
  weekday (Sunday=0 through Saturday=6), with wildcards, lists, ranges and steps.
  Both day fields must match. Validate with croncpp. Timezone conversion uses the
  system IANA timezone database through date-tz, without changing process `TZ`.
  Legacy schedules without `timezone` use UTC.
- A solar schedule stores `timezone` and a `solar` object in the existing
  `SCHEDULE` trigger payload. The object contains `event` (`sunrise` or
  `sunset`), `offsetMinutes` (an integer from -1440 to 1440), `weekdays` (one or
  more distinct integers, Sunday=0 through Saturday=6), `latitude` (-90 to 90),
  and `longitude` (-180 to 180). Positive coordinates are north and east.
- The hub calculates apparent sunrise and sunset locally from the coordinates.
  It filters by the event's date in the configured IANA timezone before adding
  the offset as elapsed minutes, then rounds the result to the nearest UTC
  minute. It skips dates without the chosen event and searches up to 366 days
  ahead. An enabled solar schedule can have a null `nextRunAt` when no event
  matches in that window. The hub checks the window again on the next UTC day.
- A timer schedule stores a `timer` object in the `SCHEDULE` trigger payload,
  with no `cron`, `solar` or `timezone`: `mode` is `once` or `interval`,
  `minutes` an integer from 1 to 43,200, and `startedAt` UTC epoch seconds set
  by the hub (a client-sent value is overwritten). It runs on the same engine as
  clock schedules, so the `tickSchedules` rules above apply. The timer starts
  when the rule is created, when it is edited to a different mode or length
  (an edit that leaves both alone keeps `startedAt`), and when it is enabled;
  enabling a rule that is already enabled restarts it. The start is rounded up
  to a whole minute, and the first run is `minutes` later: `once` runs then and
  never again, so its `nextRunAt` is null until it is restarted, and `interval`
  repeats every `minutes` from that start. A run missed while the hub is down
  is skipped, as for clock schedules. A timer is a span of elapsed time, so it
  ignores the timezone, daylight saving and the viewer's locale.
- A server timer calls `HomeStr::tickSchedules(now)` every second. It executes
  only due occurrences in the current minute, never catches up missed runs, and
  recomputes future occurrences after a clock jump. New/enabled/restored rules
  are planned strictly after the current instant. Disabled rules do not run.
- Clock schedules skip nonexistent spring-forward local times and run only at
  the first occurrence of a repeated local minute at fall-back. Solar schedules
  use the calculated UTC instant through timezone changes. `nextRunAt` is an
  optional, nullable ISO-8601 UTC timestamp in schedule rule JSON. Disabled
  schedules have null. The dashboard shows the solar event and offset, and
  formats the next run in the routine's timezone.
- Before dispatch, atomically claim the scheduled UTC minute in existing
  `automation_rules.last_fired_at`, conditioned on enabled state and prior claim.
  Restore this watermark at startup. This is at-most-once dispatch: a crash after
  claiming may leave actions incomplete; retries and replay are not automatic.
- A successful command emits before/after state only if a value actually changed,
  after releasing device/database locks. The hub broadcasts the new state and
  offers a DEVICE_STATE event to the engine. Failed/no-op commands and startup
  hydration do not fire state rules. Automation actions also emit changes.
- Equality triggers fire when the watched value enters the matching state,
  not on unrelated updates while it already matches. An API trigger with no
  `equals` watches changes to its attribute (or any change if no attribute given).
  Validate source devices, supported properties, and comparison types on creation.
- Serialize command/trigger dispatch in the hub. Queue descendant state events
  instead of recursively executing them. Each rule fires at most once per root
  event chain, capped at 64 rules and 256 actions; remaining work is dropped with
  a diagnostic when capped. Independent root changes start fresh chains.
- Attribute automation commands to actor type RULE and its rule ID. Device
  commands/automatic updates use locked state snapshots instead of borrowed
  device pointers. Future hardware drivers must use this same change path;
  physical-device monitoring is still a separate integration task.

### Delayed actions

- A routine's actions run in order. An action with `delaySeconds > 0` makes the
  run wait that many seconds first, so a routine can set a light red, wait 2
  seconds, set it blue, and wait 2 more before setting it back. Each delay counts
  from when the previous action ran, so a later delay does not include an earlier
  one. The first action's delay counts from the start of the run. Delays are whole
  seconds from 0 to 3,600; anything else is rejected with `400`.
- The run starts and records its condition result once. Actions before the first
  delay run immediately; the run then stays `RUNNING` until its last action
  finishes. The engine holds the waiting actions in memory and checks them about
  ten times a second, so an action runs within roughly a tenth of a second of its
  delay, plus however long earlier commands took. Other routines and commands are
  not blocked while a run waits.
- A manual run's response lists the actions that ran immediately and reports the
  rest in `pendingActions`; their outcomes join the run history when the run
  ends. The run history records action outcomes in order. Its final status is
  `TRUNCATED` if a limit stopped the run, `FAILED` if an action failed, or
  `SUCCEEDED` if all actions succeeded.
- A delayed action resumes the original event chain with the same visited rules
  and shared action budget. State changes it causes are queued for dispatch and
  link child runs to the run that issued the command.
- A run that has started finishes its delayed actions even if its routine is then
  disabled or edited: it uses the actions it started with. Deleting the routine
  cancels them. A device removed in the meantime makes its action fail, which is
  recorded, and the run continues.
- Waiting actions are not persisted. A hub restart drops them, and at startup
  the run is marked `INCOMPLETE` as for any unfinished run. At most 256 runs may
  wait at once; a run that would exceed that ends as `TRUNCATED` and skips its
  waiting actions. If this happens during a manual request, the response also
  sets `truncated`.
- A routine can start again while an earlier run is still waiting (for example a
  one-minute timer driving a ninety-second sequence). The runs are independent
  and their commands interleave.

### Rule persistence

- `RuleRecord` stores the rule ID, household ID, name, enabled state, trigger
  type/payload, optional condition, and ordered action list. Scheduled rule
  JSON additionally includes next-run metadata. Existing rules have a null
  condition. The condition keeps its source ID when the device is removed so
  the editor can show the missing reference and let the user replace or clear it.
- `Database::listRules(householdId)` returns only that household's complete
  records, ordered by rule ID and action sequence. An empty list is successful;
  a read failure is distinct and prevents hub startup with an incomplete list.
- `saveRule(record)` atomically saves the rule and replaces its ordered actions.
  A failed write rolls back the entire change. A rule ID belonging to a different
  household cannot be overwritten. `deleteRule(householdId, id)` deletes only a
  matching household's rule, with action deletion cascading from the schema.
- Startup loads persisted rules as well as devices. Repeated startup replaces
  the rule snapshot rather than appending duplicates. Enabled and disabled rules,
  empty action lists, trigger payloads, and action parameters survive restart.
- Creation, edits, deletion, and enable/disable changes are persisted before the in-memory
  snapshot changes. Duplicate creation returns 409, an unknown rule returns 404,
  and persistence failures return 503 without reporting a successful change.
- Rule reads return a snapshot by value; mutations are synchronized so concurrent
  creates/toggles cannot race with dashboard reads or execution.

### Automation run history

- Each dispatched routine has its own row in `automation_runs`. It belongs to
  the current household and routine, and captures the trigger type and
  configuration at dispatch, the UTC start time, status, and ordered action
  outcomes. A device-state run caused by an automation command stores the ID
  of the run that issued that command. A run keeps this ID even if the source
  routine is deleted. Deleting a routine deletes its own history.
- Insert a `RUNNING` row before the first action. Complete it with
  `SUCCEEDED` if every attempted action succeeded, `FAILED` if any failed,
  or `TRUNCATED` if the chain's action budget cut this routine short. Store
  the same action outcomes as the manual response, in execution order and
  only for this routine. The immediate manual response still covers the chain.
- Record a condition that prevents dispatch as `SKIPPED`, with an empty action
  list and a reason showing whether the source is missing, the source or
  property is unavailable, or the value differs.
- At hub startup, mark unfinished rows for the loaded household `INCOMPLETE`.
  Action outcomes are saved together at completion, so an incomplete run
  may have changed a device even when no results were recorded. History writes
  are best effort and separate from command dispatch and scheduled claims.
  Startup recovery does not dispatch or replay actions.
- Rule responses and dashboard snapshots show at most ten runs per routine,
  newest first by dispatch order. The hub pushes a fresh dashboard snapshot
  after a chain records history. The WebUI shows the last run and allows
  users to expand its results and browse earlier runs.

### Automation

1. The scheduler (`SCHEDULE`) or a device state change (`DEVICE_STATE`) produces
   a `TriggerEvent`.
2. `HomeStr::handleEvent()` offers the event to every rule; each rule's
   `evaluate()` decides for itself (disabled rules decline).
3. After a match, the hub checks the optional condition once, just before
   dispatch, against its latest device snapshot. The source must be online and
   the property must equal the saved value. A skipped rule consumes its place
   in the event chain and, for schedules, the occurrence's durable claim. The
   next occurrence follows the normal schedule.
4. Matching actions dispatch through the hub and device manager with RULE actor
   attribution; resulting state events are queued within the same bounded chain.

---

### Dashboard pins

The WebUI stores pinned device and routine IDs in browser storage under the
signed-in account ID. The Pinned section links to the current dashboard cards,
using their live names. A successful dashboard refresh drops IDs that are no
longer present. Invalid preferences are ignored. If browser storage is
unavailable, pins work for the current session.

## 3. Open items

Tracked here so the specs stay ahead of the code:

- LAN discovery of bridges and other device families (mDNS/SSDP). Hue lights
  are discovered from a bridge configured by hand; finding the bridge (SSDP or
  N-UPnP) and link-button pairing (`POST /api`) from the WebUI are not built.
- Hue room import.
- A failed discovery source is only logged; the WebUI cannot tell "nothing
  found" from "bridge unreachable".
- Registration does not carry the discovered power state, so a light that is on
  at registration shows as off until the first command.
- Driver calls run under the `DeviceManager` lock, so a slow device (up to the
  2 s timeouts) stalls other commands. Move I/O outside the lock.
- Driver-backed devices are not polled: a light switched at the wall, or a
  bridge that goes away between commands, is noticed only on the next command.
  `last_seen_at` is not written yet.
- A failed command that sets `ERROR` is not broadcast over the WebSocket.
- Delayed routine actions are held in memory only: a hub restart drops waiting
  actions (the run is marked `INCOMPLETE`). Persisting them would need a
  pending-action table and a replay policy that never repeats a command.
- Per-household scoping from the session instead of the single default
  household in `main.cpp`. Self-registered accounts join that household; a
  private household per account also needs `devices.id` to stop being globally
  unique, because a physical device's ID is derived from its hardware identity
  and saving it under a second household would take it from the first.
- Sign-up is open and unthrottled: anyone who can reach the hub can create a
  member account that controls its devices, and each attempt costs an Argon2id
  hash. Add an invite code or rate limit before exposing the hub beyond a trusted
  network. There is no email verification or password recovery.
- Per-user device assignment: the RBAC rule says a `User` controls *assigned*
  devices, but today any authenticated caller may command any device in the
  loaded household. Needs an assignment table plus a check in the controller.
