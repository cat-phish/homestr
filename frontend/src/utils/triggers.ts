import type { AutomationRule, Device, RuleCondition, SolarSchedule, TimerSchedule } from '@/types';

export interface TriggerProperty {
  value: string;
  label: string;
  kind: 'boolean' | 'number' | 'color' | 'playback' | 'status';
}

export function triggerProperties(device: Device | undefined): TriggerProperty[] {
  const power: TriggerProperty = { value: 'powerOn', label: 'Power', kind: 'boolean' };
  const status: TriggerProperty = { value: 'status', label: 'Status', kind: 'status' };
  if (device?.type === 'light') {
    return [
      power,
      status,
      { value: 'brightness', label: 'Brightness', kind: 'number' },
      { value: 'color', label: 'Color', kind: 'color' },
    ];
  }
  if (device?.type === 'speaker') {
    return [
      power,
      status,
      { value: 'connected', label: 'Connection', kind: 'boolean' },
      { value: 'volume', label: 'Volume', kind: 'number' },
      { value: 'playbackState', label: 'Playback', kind: 'playback' },
    ];
  }
  return [power, status];
}

export function nextRunLabel(rule: AutomationRule): string {
  if (!rule.enabled) {
    return rule.trigger.timer ? 'Timer stopped' : 'Schedule paused';
  }
  if (rule.trigger.timer) {
    if (!rule.nextRunAt) {
      return 'Timer finished';
    }
    // A timer is elapsed time, so show it on the viewer's own clock.
    const next = new Date(rule.nextRunAt);
    return Number.isNaN(next.getTime())
      ? 'No next run available'
      : `Next run: ${next.toLocaleString(undefined, {
          month: 'short',
          day: 'numeric',
          hour: 'numeric',
          minute: '2-digit',
        })}`;
  }
  if (!rule.nextRunAt) {
    return rule.trigger.solar
      ? `No matching ${rule.trigger.solar.event} in the next 366 days`
      : 'No next run available';
  }
  const timezone = typeof rule.trigger.timezone === 'string' ? rule.trigger.timezone : 'UTC';
  try {
    const formatted = new Intl.DateTimeFormat(undefined, {
      timeZone: timezone,
      month: 'short',
      day: 'numeric',
      hour: 'numeric',
      minute: '2-digit',
    }).format(new Date(rule.nextRunAt));
    return `Next run: ${formatted} (${timezone})`;
  } catch {
    return 'No next run available';
  }
}

export const TIMER_UNITS = [
  { value: 'minutes', label: 'minutes', minutes: 1 },
  { value: 'hours', label: 'hours', minutes: 60 },
  { value: 'days', label: 'days', minutes: 1440 },
] as const;

export type TimerUnit = (typeof TIMER_UNITS)[number]['value'];

/** Longest timer the hub accepts: 30 days. */
export const MAX_TIMER_MINUTES = 43_200;

/** Splits a length into the largest unit that divides it evenly, for editing. */
export function timerParts(minutes: number): { amount: number; unit: TimerUnit } {
  const unit = [...TIMER_UNITS].reverse().find((entry) => minutes % entry.minutes === 0);
  return { amount: minutes / (unit?.minutes ?? 1), unit: unit?.value ?? 'minutes' };
}

export function timerLabel(timer: TimerSchedule): string {
  const { amount, unit } = timerParts(timer.minutes);
  const length = `${amount} ${amount === 1 ? unit.slice(0, -1) : unit}`;
  return timer.mode === 'once' ? `Once, ${length} after it starts` : `Every ${length}`;
}

export function solarScheduleLabel(solar: SolarSchedule): string {
  const { event, offsetMinutes } = solar;
  if (offsetMinutes === 0) {
    return event === 'sunrise' ? 'At sunrise' : 'At sunset';
  }
  return `${Math.abs(offsetMinutes)} min ${offsetMinutes < 0 ? 'before' : 'after'} ${event}`;
}

function propertyValueLabel(attribute: unknown, expected: unknown): string {
  if (typeof expected === 'boolean') {
    if (attribute === 'connected') {
      return expected ? 'connected' : 'disconnected';
    }
    return expected ? 'on' : 'off';
  }
  return typeof expected === 'string' || typeof expected === 'number' ? String(expected) : '';
}

export function stateTriggerLabel(rule: AutomationRule, devices: Device[]): string {
  const source = devices.find((device) => device.id === rule.trigger.deviceId);
  const property = triggerProperties(source).find(
    (entry) => entry.value === rule.trigger.attribute,
  );
  const value = propertyValueLabel(rule.trigger.attribute, rule.trigger.equals);
  return `When ${source?.name ?? 'unavailable device'} ${property?.label.toLowerCase() ?? 'state'} ${value === '' ? 'changes' : `becomes ${value}`}`;
}

export function conditionLabel(condition: RuleCondition, devices: Device[]): string {
  const source = devices.find((device) => device.id === condition.deviceId);
  if (source === undefined) {
    return `Condition source missing (${condition.deviceId})`;
  }
  const property = triggerProperties(source).find((entry) => entry.value === condition.attribute);
  const label = property?.label.toLowerCase() ?? condition.attribute;
  return `Only if ${source.name} ${label} is ${propertyValueLabel(condition.attribute, condition.equals)}`;
}
