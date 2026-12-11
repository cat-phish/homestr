# HomeStr feature implementation plan

Work through the numbered steps in order. Each step should leave a usable
feature. The order puts run history first so later automation changes can report
what happened. The scope choices below are proposed first versions.

| Step | Deliverable | Codex model | Reasoning |
| --- | --- | --- | --- |
| 1 | Automation run history | GPT-6.2 Astra | High |
| 2 | Pin devices and routines | GPT-6.2 Sol | Low |
| 3 | Preview a manual routine | GPT-6.2 Sol | Medium |
| 4 | One-shot light timers | GPT-6.2 Astra | High |
| 5 | Sunrise and sunset routines | GPT-6.2 Astra | High |
| 6 | Conditional routines | GPT-6.2 Astra | High |
| 7 | Rooms and dashboard grouping | GPT-6.2 Sol | Medium |
| 8 | Room and floor light controls | GPT-6.2 Sol | Medium |

In the desktop picker, Low appears as Light. The recommendations use Sol for
bounded dashboard and API work, and Astra for scheduling, persistence, and
changes to rule execution. [OpenAI model and reasoning guide](https://learn.chatgpt.com/docs/models?surface=web#pick-a-reasoning-effort)

## Working through the plan

- Start from the branch containing routine editing, manual run results, and
  device activity. Read the relevant sections of [the domain model](../specs/domain-model.md)
  and [the API spec](../specs/api-spec.yaml) before starting each step.
- Follow [the repo's specs-first workflow](../CLAUDE.md). Write the applicable
  contract changes, add focused regression tests, then implement and verify.
  Update the matching status in the [roadmap](../ROADMAP.md) and
  [product backlog](../docs/backlog.md) as work lands.
- For schema changes in steps 1, 4, 6, and 7, check how an existing MariaDB
  volume will upgrade. Provide an additive upgrade alongside clean-install
  schema changes and verify both paths on disposable databases with test data.
- Run the affected backend or frontend suites and smoke-test the new path in
  the Compose UI. For automation, verify using the simulator first and then
  with a registered Hue light where hardware is available.

## 1. Automation run history

1. Define a household-scoped run record for manual, scheduled, and device-state
   executions. Include the trigger, start time, final status, and ordered
   action results. Give each downstream routine its own record and preserve a
   link to the run that caused it.
2. Record start and completion in the existing dispatch path. Reuse the action
   results already collected for manual runs. Keep history writes separate
   from command dispatch and scheduled claims. If the hub restarts mid-run,
   show that the result is incomplete and leave the existing replay policy in
   effect.
3. Show **Last run** on each routine with expandable action results. Add a
   bounded recent list per routine and refresh it when an automatic run
   finishes. Keep the existing immediate feedback when someone clicks Run.

**Done when** a scheduled run and a device-state run both appear in the UI. A
run with one failed action shows which action failed, and its results survive a
hub restart. Test a downstream chain and a restart during dispatch.

## 2. Pin devices and routines

1. Store pinned device and routine IDs in browser storage under the signed-in
   account ID. Pins are specific to that browser in this first version.
2. Add accessible pin controls and a **Pinned** section on the dashboard. Use
   the live dashboard data for each shortcut and keep the existing device and
   routine controls available in their usual locations.
3. Reconcile pins when a new dashboard snapshot arrives. Handle removed entries
   and invalid browser preferences without breaking the dashboard.

**Done when** pins survive reload, stay with the correct account on a shared
browser, and reflect a renamed or removed device or routine.

## 3. Preview a manual routine

1. Add **Preview** beside **Run** for saved manual routines. Use the saved
   action order, command labels, parameters, and current dashboard state.
2. Show each target's current state and flag missing, unavailable, or
   potentially outdated devices. Label the display as a snapshot taken from
   the dashboard because device state can change before the run.
3. Exercise the existing Run path from the routine card after closing the
   preview. Opening the preview only reads the saved configuration and device
   snapshot.

**Done when** a multi-device preview shows the saved order, flags an offline
device, and leaves devices and activity history untouched.

## 4. One-shot light timers

1. Specify **Turn off in…** for supported lights, with one active timer per
   light. Store its UTC deadline and creator on the hub. Let the creator or a
   household admin cancel it until the hub claims it for execution.
2. Use the hub's scheduler and existing device command path. Claim the timer
   durably before dispatch to prevent duplicate commands. Restore pending
   timers after restart. Mark a timer missed when its deadline passed while
   the hub was down. If a crash leaves execution uncertain, show an unknown
   outcome and keep the timer from dispatching again.
3. Add the device-card countdown, cancellation, and outcome. Sync deadline and
   status after reconnect, then derive the displayed countdown from the saved
   deadline.

**Done when** a timer fires once with the browser closed, cancellation prevents
dispatch, a restart before the deadline preserves it, and a deadline missed
during downtime has a visible outcome. Test cancellation racing the claim.

## 5. Sunrise and sunset routines

1. Add a solar schedule option to the existing scheduled-routine editor.
   Capture sunrise or sunset, a signed offset, weekdays, timezone, and
   coordinates. Compute times locally on the hub. Apply the weekday filter to
   the local date of the solar event before applying the offset.
2. Extend the schedule service to compute the next UTC run. Keep existing cron
   routines compatible and reuse durable scheduled-minute claims. For a local
   date without the chosen solar event, skip that date and show when there is
   no upcoming event in the search window.
3. Show the configured event and next local run time in the dashboard. Confirm
   that edits recalculate the next run and that pause and resume behave like
   other scheduled routines.

**Done when** a porch-light routine can run 20 minutes before sunset, shows a
correct next run before and after a timezone offset change, and fires only once
for a claimed occurrence. Check known solar times, offsets across midnight, and
dates without sunrise or sunset.

## 6. Conditional routines

1. Add one optional device-property equality condition to scheduled and
   device-state routines. Reuse the typed device properties in the current
   trigger editor. Specify evaluation against the hub's latest snapshot just
   before the first action. A missing or unavailable source causes a skip.
2. Persist and validate the condition, including its property and expected
   value type. Existing routines load with no condition. If a referenced
   device is removed, show the missing reference and allow the rule to be
   repaired.
3. When a trigger matches, evaluate the condition once. Log an unmet or
   unavailable condition as **Skipped** with its reason in run history. Treat a
   skipped schedule as consumed for that occurrence, with the next occurrence
   following the normal schedule.

**Done when** a 10 p.m. hallway routine runs only when the light is on and the
history explains skipped runs. Verify device-state triggers, missing source
devices, and legacy rules with no condition.

## 7. Rooms and dashboard grouping

1. Add household-scoped rooms with a name and optional floor label. Assign a
   device to at most one room. Existing devices start unassigned. Reuse the
   existing administrator guard for room management and device assignment.
2. Add room creation, rename, deletion, and device reassignment to the WebUI.
   Deleting a room moves its devices to **Unassigned** and preserves their
   registrations and routine references.
3. Group dashboard devices by floor and room and keep pinned shortcuts
   available. Include room and assignment changes in dashboard refreshes for
   other connected clients.

**Done when** an admin can organize existing Hue lights and speakers into
rooms, see the same layout after restart, and remove a room without removing
its devices. Verify admin and regular-member behavior.

## 8. Room and floor light controls

1. Add **All lights off** for a room or floor. Resolve the current membership
   on the hub and send each light through the existing authorization, command,
   and audit path using the signed-in actor.
2. Return per-light outcomes and show partial failures. Use dashboard snapshots
   or live device updates to reflect each light's resulting state.
3. Cover a room containing a speaker, a floor with multiple rooms, an empty
   group, and an unreachable light. Verify the action affects only lights in
   the selected group.

**Done when** all downstairs lights can be turned off in one action, upstairs
devices remain unaffected, and the UI names any light that failed to respond.
