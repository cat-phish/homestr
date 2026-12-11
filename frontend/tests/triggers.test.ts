import { describe, expect, it } from 'vitest';

import type { AutomationRule } from '@/types';
import { nextRunLabel, timerLabel, timerParts } from '@/utils/triggers';

const timerRule = (overrides: Partial<AutomationRule> = {}): AutomationRule => ({
  id: 't1',
  name: 'Timer',
  enabled: true,
  triggerType: 'SCHEDULE',
  trigger: { timer: { mode: 'interval', minutes: 30, startedAt: 1_800_000_000 } },
  actions: [],
  nextRunAt: '2026-12-01T10:00:00Z',
  ...overrides,
});

describe('timerParts', () => {
  it('uses the largest unit that divides the length evenly', () => {
    expect(timerParts(1)).toEqual({ amount: 1, unit: 'minutes' });
    expect(timerParts(90)).toEqual({ amount: 90, unit: 'minutes' });
    expect(timerParts(120)).toEqual({ amount: 2, unit: 'hours' });
    expect(timerParts(1440)).toEqual({ amount: 1, unit: 'days' });
    expect(timerParts(43_200)).toEqual({ amount: 30, unit: 'days' });
  });
});

describe('timerLabel', () => {
  it('describes both modes with singular and plural units', () => {
    expect(timerLabel({ mode: 'interval', minutes: 120 })).toBe('Every 2 hours');
    expect(timerLabel({ mode: 'interval', minutes: 1 })).toBe('Every 1 minute');
    expect(timerLabel({ mode: 'once', minutes: 45 })).toBe('Once, 45 minutes after it starts');
    expect(timerLabel({ mode: 'once', minutes: 1440 })).toBe('Once, 1 day after it starts');
  });
});

describe('nextRunLabel for timers', () => {
  it('shows the next run on the viewer clock rather than a routine timezone', () => {
    const label = nextRunLabel(timerRule());
    expect(label).toMatch(/^Next run: /);
    expect(label).not.toContain('UTC');
  });

  it('says a stopped, finished or unreadable timer plainly', () => {
    expect(nextRunLabel(timerRule({ enabled: false, nextRunAt: null }))).toBe('Timer stopped');
    expect(nextRunLabel(timerRule({ nextRunAt: null }))).toBe('Timer finished');
    expect(nextRunLabel(timerRule({ nextRunAt: 'not a date' }))).toBe('No next run available');
  });
});
