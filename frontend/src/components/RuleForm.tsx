import { useRef, useState } from 'react';

import { api, ApiError } from '@/api/client';
import type {
  AutomationRule,
  Device,
  RuleAction,
  RuleCondition,
  SolarSchedule,
  TimerSchedule,
  TriggerType,
} from '@/types';
import { MAX_ACTION_DELAY_SECONDS } from '@/utils/actionDelay';
import { commandLabel } from '@/utils/commandLabel';
import { createId } from '@/utils/id';
import {
  MAX_TIMER_MINUTES,
  TIMER_UNITS,
  timerParts,
  triggerProperties,
  type TimerUnit,
  type TriggerProperty,
} from '@/utils/triggers';

interface RuleFormProps {
  devices: Device[];
  rule?: AutomationRule | undefined;
  onSaved: (rule: AutomationRule) => void;
  onCancel: () => void;
}

interface DraftAction {
  key: string;
  deviceId: string;
  command: string;
  level: string;
  color: string;
  track: string;
  delay: string;
  original?: RuleAction;
}

function newAction(): DraftAction {
  return {
    key: createId(),
    deviceId: '',
    command: 'turnOn',
    level: '50',
    color: '#ffffff',
    track: '',
    delay: '0',
  };
}

function commands(device: Device | undefined): { value: string; label: string }[] {
  const common = [
    { value: 'turnOn', label: 'Turn on' },
    { value: 'turnOff', label: 'Turn off' },
  ];
  if (device?.type === 'light') {
    return [
      ...common,
      { value: 'setBrightness', label: 'Set brightness' },
      { value: 'setColor', label: 'Set color' },
    ];
  }
  if (device?.type === 'speaker') {
    return [
      ...common,
      { value: 'connect', label: 'Connect' },
      { value: 'play', label: 'Play' },
      { value: 'pause', label: 'Pause' },
      { value: 'setVolume', label: 'Set volume' },
    ];
  }
  return common;
}

function draftValue(value: unknown, fallback: string): string {
  return typeof value === 'string' || typeof value === 'number' || typeof value === 'boolean'
    ? String(value)
    : fallback;
}

interface ComparisonDraft {
  deviceId: string;
  attribute: string;
  value: string;
  anyValue: boolean;
}

function selectedProperty(draft: ComparisonDraft, devices: Device[]): TriggerProperty | undefined {
  const device = devices.find((entry) => entry.id === draft.deviceId);
  return device && triggerProperties(device).find((property) => property.value === draft.attribute);
}

const defaultValues: Record<TriggerProperty['kind'], string> = {
  boolean: 'true',
  number: '50',
  color: '#ffffff',
  playback: 'PLAYING',
  status: 'ONLINE',
};

function comparisonDraft(
  comparison: Record<string, unknown> | RuleCondition | null | undefined,
  devices: Device[],
  allowsAny = false,
): ComparisonDraft {
  const draft = {
    deviceId: draftValue(comparison?.deviceId, ''),
    attribute: draftValue(comparison?.attribute, allowsAny && comparison ? '' : 'powerOn'),
    value: '',
    anyValue: allowsAny && comparison !== undefined && comparison?.equals === undefined,
  };
  const property = selectedProperty(draft, devices);
  draft.value = draftValue(comparison?.equals, defaultValues[property?.kind ?? 'boolean']);
  return draft;
}

function comparisonValue(
  property: TriggerProperty,
  value: string,
): { equals: RuleCondition['equals'] } | { error: string } {
  if (property.kind === 'boolean') {
    return { equals: value === 'true' };
  }
  if (property.kind === 'number') {
    const number = Number(value);
    return value.trim() !== '' && Number.isInteger(number) && number >= 0 && number <= 100
      ? { equals: number }
      : { error: 'The condition must be a whole number from 0 to 100.' };
  }
  if (property.kind === 'color' && !/^#[0-9a-f]{6}$/i.test(value)) {
    return { error: 'Choose a valid condition color.' };
  }
  return { equals: value };
}

interface ComparisonFieldsProps {
  mode: 'trigger' | 'condition';
  devices: Device[];
  draft: ComparisonDraft;
  onChange: (draft: ComparisonDraft) => void;
}

function ComparisonFields({ mode, devices, draft, onChange }: ComparisonFieldsProps) {
  const { deviceId, attribute, value, anyValue } = draft;
  const allowsAny = mode === 'trigger';
  const source = devices.find((device) => device.id === deviceId);
  const properties = triggerProperties(source);
  const property = selectedProperty(draft, devices);
  const choices =
    property?.kind === 'boolean'
      ? attribute === 'connected'
        ? { true: 'Connected', false: 'Disconnected' }
        : { true: 'On', false: 'Off' }
      : property?.kind === 'playback'
        ? { PLAYING: 'Playing', PAUSED: 'Paused', STOPPED: 'Stopped' }
        : property?.kind === 'status'
          ? { ONLINE: 'Online', OFFLINE: 'Offline', ERROR: 'Error' }
          : undefined;
  const valueId = `${mode}-value`;
  return (
    <div className="trigger-settings">
      <div>
        <label htmlFor={`${mode}-device`}>
          {allowsAny ? 'Trigger device' : 'Condition device'}
        </label>
        <select
          id={`${mode}-device`}
          value={deviceId}
          required
          onChange={(event) =>
            onChange({
              deviceId: event.target.value,
              attribute: 'powerOn',
              value: 'true',
              anyValue: false,
            })
          }
        >
          <option value="">Select a device</option>
          {deviceId && source === undefined && (
            <option value={deviceId} disabled>
              Missing device ({deviceId})
            </option>
          )}
          {devices.map((device) => (
            <option key={device.id} value={device.id}>
              {device.name}
            </option>
          ))}
        </select>
      </div>
      <div>
        <label htmlFor={`${mode}-property`}>{allowsAny ? 'Property' : 'Condition property'}</label>
        <select
          id={`${mode}-property`}
          disabled={source === undefined}
          value={attribute}
          onChange={(event) => {
            const selected = properties.find((entry) => entry.value === event.target.value);
            onChange({
              ...draft,
              attribute: event.target.value,
              value: defaultValues[selected?.kind ?? 'boolean'],
            });
          }}
        >
          {allowsAny && <option value="">Any property</option>}
          {properties.map((entry) => (
            <option key={entry.value} value={entry.value}>
              {entry.label}
            </option>
          ))}
        </select>
      </div>
      {property !== undefined && (
        <div>
          {allowsAny && (
            <label>
              <input
                type="checkbox"
                checked={anyValue}
                onChange={(event) => onChange({ ...draft, anyValue: event.target.checked })}
              />
              Any change
            </label>
          )}
          {!anyValue && (
            <>
              <label htmlFor={valueId}>{allowsAny ? 'Becomes' : 'Equals'}</label>
              {choices ? (
                <select
                  id={valueId}
                  value={value}
                  onChange={(event) => onChange({ ...draft, value: event.target.value })}
                >
                  {Object.entries(choices).map(([value, label]) => (
                    <option key={value} value={value}>
                      {label}
                    </option>
                  ))}
                </select>
              ) : (
                <input
                  id={valueId}
                  type={property.kind === 'color' ? 'color' : 'number'}
                  min={0}
                  max={100}
                  step={1}
                  required
                  value={value}
                  onChange={(event) => onChange({ ...draft, value: event.target.value })}
                />
              )}
            </>
          )}
        </div>
      )}
    </div>
  );
}

export function RuleForm({ devices, rule, onSaved, onCancel }: RuleFormProps) {
  const existingCron = typeof rule?.trigger.cron === 'string' ? rule.trigger.cron.trim() : '';
  const simpleSchedule = /^(\d{1,2})\s+(\d{1,2})\s+\*\s+\*\s+(\*|[0-6](?:,[0-6])*)$/.exec(
    existingCron,
  );
  const [name, setName] = useState(rule?.name ?? '');
  const [triggerType, setTriggerType] = useState<TriggerType>(rule?.triggerType ?? 'MANUAL');
  const solar = rule?.triggerType === 'SCHEDULE' ? rule.trigger.solar : undefined;
  const timer = rule?.triggerType === 'SCHEDULE' ? rule.trigger.timer : undefined;
  const timerStart = timerParts(timer?.minutes ?? 30);
  const [useTimer, setUseTimer] = useState(timer !== undefined);
  const [timerMode, setTimerMode] = useState<TimerSchedule['mode']>(timer?.mode ?? 'once');
  const [timerAmount, setTimerAmount] = useState(String(timerStart.amount));
  const [timerUnit, setTimerUnit] = useState<TimerUnit>(timerStart.unit);
  const [useSolar, setUseSolar] = useState(solar !== undefined);
  const [solarEvent, setSolarEvent] = useState<SolarSchedule['event']>(solar?.event ?? 'sunset');
  const [offsetMinutes, setOffsetMinutes] = useState(draftValue(solar?.offsetMinutes, '0'));
  const [latitude, setLatitude] = useState(draftValue(solar?.latitude, ''));
  const [longitude, setLongitude] = useState(draftValue(solar?.longitude, ''));
  const [time, setTime] = useState(
    simpleSchedule
      ? `${simpleSchedule[2]!.padStart(2, '0')}:${simpleSchedule[1]!.padStart(2, '0')}`
      : '22:00',
  );
  const [cron, setCron] = useState(existingCron);
  const useCron = !useSolar && existingCron !== '' && simpleSchedule === null;
  const [timezone, setTimezone] = useState(() => {
    if (rule?.triggerType === 'SCHEDULE') {
      return typeof rule.trigger.timezone === 'string' ? rule.trigger.timezone : 'UTC';
    }
    return Intl.DateTimeFormat().resolvedOptions().timeZone || 'UTC';
  });
  const [days, setDays] = useState(
    solar?.weekdays ??
      (simpleSchedule?.[3] && simpleSchedule[3] !== '*'
        ? [...new Set(simpleSchedule[3].split(',').map(Number))]
        : [0, 1, 2, 3, 4, 5, 6]),
  );
  const [stateTrigger, setStateTrigger] = useState(() =>
    comparisonDraft(rule?.triggerType === 'DEVICE_STATE' ? rule.trigger : undefined, devices, true),
  );
  const [conditional, setConditional] = useState(Boolean(rule?.condition));
  const [condition, setCondition] = useState(() => comparisonDraft(rule?.condition, devices));
  const [actions, setActions] = useState<DraftAction[]>(() =>
    rule
      ? rule.actions.map((action) => ({
          ...newAction(),
          deviceId: action.deviceId,
          command: action.command,
          level: draftValue(action.params.level, '50'),
          color: draftValue(action.params.color, '#ffffff'),
          track: draftValue(action.params.track, ''),
          delay: draftValue(action.delaySeconds, '0'),
          original: action,
        }))
      : [newAction()],
  );
  const [pending, setPending] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const saving = useRef(false);
  const ruleId = useRef<string | null>(null);

  const updateAction = (key: string, changes: Partial<DraftAction>): void => {
    setActions((current) =>
      current.map((action) => (action.key === key ? { ...action, ...changes } : action)),
    );
  };

  const moveAction = (index: number, direction: number): void => {
    setActions((current) => {
      const destination = index + direction;
      const moved = current[index];
      if (moved === undefined || destination < 0 || destination >= current.length) {
        return current;
      }
      const next = [...current];
      next.splice(index, 1);
      next.splice(destination, 0, moved);
      return next;
    });
  };

  const save = async (event: React.FormEvent<HTMLFormElement>): Promise<void> => {
    event.preventDefault();
    if (saving.current) {
      return;
    }
    setError(null);
    const trimmedName = name.trim();
    if (trimmedName.length === 0 || trimmedName.length > 100) {
      setError('Enter a routine name of 1 to 100 characters.');
      return;
    }
    const trigger: AutomationRule['trigger'] =
      rule?.triggerType === triggerType ? { ...rule.trigger } : {};
    if (triggerType === 'SCHEDULE' && useTimer) {
      const unit = TIMER_UNITS.find((entry) => entry.value === timerUnit);
      const amount = Number(timerAmount);
      const minutes = amount * (unit?.minutes ?? 1);
      if (
        timerAmount.trim() === '' ||
        !Number.isInteger(amount) ||
        amount < 1 ||
        minutes > MAX_TIMER_MINUTES
      ) {
        setError('Enter a whole number for the timer, from 1 minute up to 30 days.');
        return;
      }
      // A timer has no clock or timezone; the hub sets when it starts.
      delete trigger.cron;
      delete trigger.solar;
      delete trigger.timezone;
      trigger.timer = { mode: timerMode, minutes };
    } else if (triggerType === 'SCHEDULE') {
      delete trigger.timer;
      if (!useSolar && !useCron && !/^([01]\d|2[0-3]):[0-5]\d$/.test(time)) {
        setError('Choose a valid time.');
        return;
      }
      try {
        new Intl.DateTimeFormat(undefined, { timeZone: timezone.trim() }).format();
      } catch {
        setError('Enter a valid timezone, such as America/Los_Angeles or UTC.');
        return;
      }
      if (timezone.trim() === '') {
        setError('Enter a valid timezone.');
        return;
      }
      if (!useCron && days.length === 0) {
        setError('Select at least one day.');
        return;
      }
      trigger.timezone = timezone.trim();
      if (useSolar) {
        const lat = Number(latitude);
        const lon = Number(longitude);
        const offset = Number(offsetMinutes);
        if (
          latitude === '' ||
          longitude === '' ||
          !(lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180)
        ) {
          setError('Enter a latitude from -90 to 90 and a longitude from -180 to 180.');
          return;
        }
        if (offsetMinutes === '' || !Number.isInteger(offset) || Math.abs(offset) > 1440) {
          setError('Enter an offset of -1440 to 1440 whole minutes.');
          return;
        }
        delete trigger.cron;
        trigger.solar = {
          event: solarEvent,
          offsetMinutes: offset,
          weekdays: [...days].sort(),
          latitude: lat,
          longitude: lon,
        };
      } else {
        delete trigger.solar;
        const [hour, minute] = time.split(':');
        trigger.cron = useCron
          ? cron.trim()
          : `${Number(minute)} ${Number(hour)} * * ${days.length === 7 ? '*' : [...days].sort().join(',')}`;
      }
    } else if (triggerType === 'DEVICE_STATE') {
      const property = selectedProperty(stateTrigger, devices);
      if (
        !devices.some((device) => device.id === stateTrigger.deviceId) ||
        (stateTrigger.attribute !== '' && property === undefined)
      ) {
        setError('Select a trigger device and property.');
        return;
      }
      trigger.deviceId = stateTrigger.deviceId;
      delete trigger.attribute;
      delete trigger.equals;
      if (property !== undefined) {
        trigger.attribute = property.value;
        if (!stateTrigger.anyValue) {
          const comparison = comparisonValue(property, stateTrigger.value);
          if ('error' in comparison) {
            setError(comparison.error);
            return;
          }
          trigger.equals = comparison.equals;
        }
      }
    }
    let savedCondition: RuleCondition | undefined;
    if (triggerType !== 'MANUAL' && conditional) {
      const property = selectedProperty(condition, devices);
      if (property === undefined) {
        setError('Select a condition device and property.');
        return;
      }
      const comparison = comparisonValue(property, condition.value);
      if ('error' in comparison) {
        setError(comparison.error);
        return;
      }
      savedCondition = {
        deviceId: condition.deviceId,
        attribute: property.value,
        equals: comparison.equals,
      };
    }
    const validated: RuleAction[] = [];
    for (const [index, action] of actions.entries()) {
      const device = devices.find((entry) => entry.id === action.deviceId);
      if (device === undefined) {
        setError(`Action ${index + 1}: select a device that is still registered.`);
        return;
      }
      const sameAction =
        action.original?.deviceId === device.id && action.original.command === action.command;
      if (!sameAction && !commands(device).some((command) => command.value === action.command)) {
        setError(`Action ${index + 1}: select a supported command.`);
        return;
      }
      const params = sameAction ? { ...action.original?.params } : {};
      if (action.command === 'setBrightness' || action.command === 'setVolume') {
        const level = Number(action.level);
        if (action.level.trim() === '' || !Number.isInteger(level) || level < 0 || level > 100) {
          setError(`Action ${index + 1}: enter a whole number from 0 to 100.`);
          return;
        }
        params.level = level;
      } else if (action.command === 'setColor') {
        if (!/^#[0-9a-f]{6}$/i.test(action.color)) {
          setError(`Action ${index + 1}: choose a valid color.`);
          return;
        }
        params.color = action.color;
      } else if (action.command === 'play') {
        if (action.track.trim() !== '') {
          params.track = action.track.trim();
        } else {
          delete params.track;
        }
      }
      const delay = Number(action.delay);
      if (
        action.delay.trim() === '' ||
        !Number.isInteger(delay) ||
        delay < 0 ||
        delay > MAX_ACTION_DELAY_SECONDS
      ) {
        setError(
          `Action ${index + 1}: enter a wait of 0 to ${MAX_ACTION_DELAY_SECONDS} whole seconds.`,
        );
        return;
      }
      validated.push({
        deviceId: device.id,
        command: action.command,
        params,
        ...(delay > 0 && { delaySeconds: delay }),
      });
    }
    if (validated.length === 0 && rule?.actions.length !== 0) {
      setError('Add at least one action.');
      return;
    }
    saving.current = true;
    setPending(true);
    try {
      const definition = {
        name: trimmedName,
        triggerType,
        trigger,
        actions: validated,
        ...(savedCondition && { condition: savedCondition }),
      };
      const saved = rule
        ? await api.updateRule(rule.id, definition)
        : await api.createRule({
            id: (ruleId.current ??= createId()),
            enabled: true,
            ...definition,
          });
      onSaved(saved);
    } catch (cause) {
      setError(
        cause instanceof ApiError
          ? cause.message
          : 'Could not save the routine. Check your connection and retry.',
      );
    } finally {
      saving.current = false;
      setPending(false);
    }
  };

  return (
    <form
      className="rule-form"
      aria-labelledby="routine-editor-title"
      noValidate
      onSubmit={(event) => void save(event)}
    >
      <h3 id="routine-editor-title">{rule ? 'Edit routine' : 'New routine'}</h3>
      <p>
        Choose when this routine runs and which actions it performs. Actions run in the order shown.
      </p>
      <fieldset className="rule-form__fields" disabled={pending}>
        <label htmlFor="routine-name">Routine name</label>
        <input
          id="routine-name"
          autoFocus
          maxLength={100}
          required
          value={name}
          placeholder="e.g. Leaving home"
          onChange={(event) => setName(event.target.value)}
        />
        <div className="rule-form__trigger">
          <label htmlFor="trigger-type">When to run</label>
          <select
            id="trigger-type"
            value={triggerType}
            onChange={(event) => setTriggerType(event.target.value as TriggerType)}
          >
            <option value="MANUAL">Manually</option>
            <option value="SCHEDULE">On a schedule</option>
            <option value="DEVICE_STATE">When a device changes</option>
          </select>
          {triggerType === 'SCHEDULE' && (
            <div className="trigger-settings">
              <div>
                <label htmlFor="schedule-type">Schedule type</label>
                <select
                  id="schedule-type"
                  value={useTimer ? 'timer' : useSolar ? 'solar' : 'clock'}
                  onChange={(event) => {
                    setUseTimer(event.target.value === 'timer');
                    setUseSolar(event.target.value === 'solar');
                  }}
                >
                  <option value="clock">Fixed time</option>
                  <option value="solar">Sunrise or sunset</option>
                  <option value="timer">Timer</option>
                </select>
              </div>
              {useTimer && (
                <>
                  <div>
                    <label htmlFor="timer-mode">Timer type</label>
                    <select
                      id="timer-mode"
                      value={timerMode}
                      onChange={(event) =>
                        setTimerMode(event.target.value as TimerSchedule['mode'])
                      }
                    >
                      <option value="once">Run once, after a delay</option>
                      <option value="interval">Repeat every</option>
                    </select>
                  </div>
                  <div>
                    <label htmlFor="timer-amount">
                      {timerMode === 'once' ? 'Run after' : 'Repeat every'}
                    </label>
                    <div className="timer-length">
                      <input
                        id="timer-amount"
                        type="number"
                        min={1}
                        step={1}
                        required
                        value={timerAmount}
                        onChange={(event) => setTimerAmount(event.target.value)}
                        aria-describedby="timer-help"
                      />
                      <select
                        aria-label="Timer unit"
                        value={timerUnit}
                        onChange={(event) => setTimerUnit(event.target.value as TimerUnit)}
                      >
                        {TIMER_UNITS.map((unit) => (
                          <option key={unit.value} value={unit.value}>
                            {unit.label}
                          </option>
                        ))}
                      </select>
                    </div>
                    <small id="timer-help">
                      {timerMode === 'once'
                        ? 'Counts from when the routine is saved or enabled, then stops. Use Restart timer to run it again.'
                        : 'The first run is one period after the routine is saved or enabled.'}{' '}
                      Up to 30 days. Runs missed while the hub is off are skipped.
                    </small>
                  </div>
                </>
              )}
              {useTimer ? null : useSolar ? (
                <>
                  <div>
                    <label htmlFor="solar-event">Solar event</label>
                    <select
                      id="solar-event"
                      value={solarEvent}
                      onChange={(event) =>
                        setSolarEvent(event.target.value as SolarSchedule['event'])
                      }
                    >
                      <option value="sunrise">Sunrise</option>
                      <option value="sunset">Sunset</option>
                    </select>
                  </div>
                  <div>
                    <label htmlFor="solar-offset">Offset (minutes)</label>
                    <input
                      id="solar-offset"
                      type="number"
                      min={-1440}
                      max={1440}
                      required
                      value={offsetMinutes}
                      onChange={(event) => setOffsetMinutes(event.target.value)}
                      aria-describedby="solar-offset-help"
                    />
                    <small id="solar-offset-help">
                      Use a negative number to run before the event.
                    </small>
                  </div>
                  <div>
                    <label htmlFor="solar-latitude">Latitude</label>
                    <input
                      id="solar-latitude"
                      type="number"
                      min={-90}
                      max={90}
                      step="any"
                      required
                      value={latitude}
                      onChange={(event) => setLatitude(event.target.value)}
                      aria-describedby="solar-latitude-help"
                    />
                    <small id="solar-latitude-help">Positive values are north.</small>
                  </div>
                  <div>
                    <label htmlFor="solar-longitude">Longitude</label>
                    <input
                      id="solar-longitude"
                      type="number"
                      min={-180}
                      max={180}
                      step="any"
                      required
                      value={longitude}
                      onChange={(event) => setLongitude(event.target.value)}
                      aria-describedby="solar-longitude-help"
                    />
                    <small id="solar-longitude-help">Positive values are east.</small>
                  </div>
                </>
              ) : useCron ? (
                <div>
                  <label htmlFor="schedule-cron">Cron schedule</label>
                  <input
                    id="schedule-cron"
                    required
                    value={cron}
                    onChange={(event) => setCron(event.target.value)}
                  />
                </div>
              ) : (
                <div>
                  <label htmlFor="schedule-time">Time</label>
                  <input
                    id="schedule-time"
                    type="time"
                    required
                    value={time}
                    onChange={(event) => setTime(event.target.value)}
                  />
                </div>
              )}
              {!useTimer && (
                <div>
                  <label htmlFor="schedule-timezone">Timezone</label>
                  <input
                    id="schedule-timezone"
                    required
                    value={timezone}
                    onChange={(event) => setTimezone(event.target.value)}
                    placeholder="America/Los_Angeles"
                  />
                  <small>Uses this timezone. Missed runs are skipped.</small>
                </div>
              )}
              {!useCron && !useTimer && (
                <fieldset className="schedule-days">
                  <legend>{useSolar ? 'Days of the solar event' : 'Days'}</legend>
                  {[
                    'Sunday',
                    'Monday',
                    'Tuesday',
                    'Wednesday',
                    'Thursday',
                    'Friday',
                    'Saturday',
                  ].map((day, index) => (
                    <label key={day}>
                      <input
                        type="checkbox"
                        checked={days.includes(index)}
                        onChange={(event) =>
                          setDays((current) =>
                            event.target.checked
                              ? [...current, index]
                              : current.filter((entry) => entry !== index),
                          )
                        }
                      />
                      {day}
                    </label>
                  ))}
                </fieldset>
              )}
            </div>
          )}
          {triggerType === 'DEVICE_STATE' && (
            <ComparisonFields
              mode="trigger"
              devices={devices}
              draft={stateTrigger}
              onChange={setStateTrigger}
            />
          )}
          {triggerType !== 'MANUAL' && (
            <div className="trigger-settings">
              <label>
                <input
                  type="checkbox"
                  checked={conditional}
                  onChange={(event) => setConditional(event.target.checked)}
                />
                Only run if
              </label>
              {conditional && (
                <ComparisonFields
                  mode="condition"
                  devices={devices}
                  draft={condition}
                  onChange={setCondition}
                />
              )}
            </div>
          )}
        </div>
        <ol className="rule-form__actions">
          {actions.map((action, index) => {
            const device = devices.find((entry) => entry.id === action.deviceId);
            const availableCommands = commands(device);
            if (
              action.original?.deviceId === action.deviceId &&
              action.original.command === action.command &&
              !availableCommands.some((command) => command.value === action.command)
            ) {
              availableCommands.push({
                value: action.command,
                label: commandLabel(action.command),
              });
            }
            return (
              <li key={action.key}>
                <fieldset className="rule-action">
                  <legend>Action {index + 1}</legend>
                  <div className="rule-action__inputs">
                    <div>
                      <label htmlFor={`device-${action.key}`}>Device</label>
                      <select
                        id={`device-${action.key}`}
                        required
                        value={action.deviceId}
                        onChange={(event) => {
                          const selected = devices.find((entry) => entry.id === event.target.value);
                          updateAction(action.key, {
                            deviceId: event.target.value,
                            command: 'turnOn',
                            track: '',
                            level: String(
                              selected?.type === 'light'
                                ? selected.brightness
                                : selected?.type === 'speaker'
                                  ? selected.volume
                                  : 50,
                            ),
                            color: selected?.type === 'light' ? selected.color : '#ffffff',
                          });
                        }}
                      >
                        <option value="">Select a device</option>
                        {devices.map((entry) => (
                          <option key={entry.id} value={entry.id}>
                            {entry.name}
                            {entry.status === 'ONLINE' ? '' : ' (offline)'}
                          </option>
                        ))}
                      </select>
                    </div>
                    <div>
                      <label htmlFor={`command-${action.key}`}>Command</label>
                      <select
                        id={`command-${action.key}`}
                        name="command"
                        disabled={device === undefined}
                        value={action.command}
                        onChange={(event) =>
                          updateAction(action.key, { command: event.target.value })
                        }
                      >
                        {availableCommands.map((command) => (
                          <option key={command.value} value={command.value}>
                            {command.label}
                          </option>
                        ))}
                      </select>
                    </div>
                    {(action.command === 'setBrightness' || action.command === 'setVolume') && (
                      <div>
                        <label htmlFor={`level-${action.key}`}>
                          {action.command === 'setBrightness' ? 'Brightness' : 'Volume'}
                        </label>
                        <input
                          id={`level-${action.key}`}
                          type="number"
                          min={0}
                          max={100}
                          step={1}
                          required
                          value={action.level}
                          onChange={(event) =>
                            updateAction(action.key, { level: event.target.value })
                          }
                        />
                        <small>0–100</small>
                      </div>
                    )}
                    {action.command === 'setColor' && (
                      <div>
                        <label htmlFor={`color-${action.key}`}>Color</label>
                        <input
                          id={`color-${action.key}`}
                          type="color"
                          value={action.color}
                          onChange={(event) =>
                            updateAction(action.key, { color: event.target.value })
                          }
                        />
                      </div>
                    )}
                    {action.command === 'play' && (
                      <div>
                        <label htmlFor={`track-${action.key}`}>Track (optional)</label>
                        <input
                          id={`track-${action.key}`}
                          value={action.track}
                          onChange={(event) =>
                            updateAction(action.key, { track: event.target.value })
                          }
                        />
                      </div>
                    )}
                    <div>
                      <label htmlFor={`delay-${action.key}`}>Wait before running (seconds)</label>
                      <input
                        id={`delay-${action.key}`}
                        type="number"
                        min={0}
                        max={MAX_ACTION_DELAY_SECONDS}
                        step={1}
                        required
                        value={action.delay}
                        onChange={(event) =>
                          updateAction(action.key, { delay: event.target.value })
                        }
                        aria-describedby={`delay-help-${action.key}`}
                      />
                      <small id={`delay-help-${action.key}`}>
                        {index === 0
                          ? 'Counted from when the routine starts. 0 runs it right away.'
                          : 'Counted from when the previous action runs. 0 runs it right after.'}
                      </small>
                    </div>
                  </div>
                  <div className="rule-action__buttons">
                    <button
                      type="button"
                      aria-label={`Move action ${index + 1} up`}
                      disabled={index === 0}
                      onClick={() => moveAction(index, -1)}
                    >
                      Move up
                    </button>
                    <button
                      type="button"
                      aria-label={`Move action ${index + 1} down`}
                      disabled={index === actions.length - 1}
                      onClick={() => moveAction(index, 1)}
                    >
                      Move down
                    </button>
                    <button
                      type="button"
                      aria-label={`Remove action ${index + 1}`}
                      disabled={actions.length === 1}
                      onClick={() =>
                        setActions((current) => current.filter((entry) => entry.key !== action.key))
                      }
                    >
                      Remove
                    </button>
                  </div>
                </fieldset>
              </li>
            );
          })}
        </ol>
        <button type="button" onClick={() => setActions((current) => [...current, newAction()])}>
          Add action
        </button>
        {actions.some((action) =>
          devices.some((device) => device.id === action.deviceId && device.status !== 'ONLINE'),
        ) && <p>Offline devices may not respond when the routine runs.</p>}
        <div className="rule-form__buttons">
          <button type="submit">{pending ? 'Saving…' : 'Save routine'}</button>
          <button type="button" onClick={onCancel}>
            Cancel
          </button>
        </div>
      </fieldset>
      {error !== null && <p role="alert">{error}</p>}
    </form>
  );
}
