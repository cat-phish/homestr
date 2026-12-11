import { describe, expect, it } from 'vitest';

import { delayLabel } from '@/utils/actionDelay';

describe('delayLabel', () => {
  it('says nothing for an action that does not wait', () => {
    expect(delayLabel(undefined, true)).toBeNull();
    expect(delayLabel(0, false)).toBeNull();
  });

  it('counts the first action from the start and later ones from the previous action', () => {
    expect(delayLabel(2, true)).toBe('after 2 s');
    expect(delayLabel(2, false)).toBe('2 s after the previous action');
  });

  it('uses minutes for whole minutes', () => {
    expect(delayLabel(60, false)).toBe('1 min after the previous action');
    expect(delayLabel(90, false)).toBe('90 s after the previous action');
    expect(delayLabel(3600, true)).toBe('after 60 min');
  });
});
