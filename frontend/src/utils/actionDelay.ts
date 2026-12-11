/** Longest wait the hub accepts before a routine action: one hour. */
export const MAX_ACTION_DELAY_SECONDS = 3600;

/** "after 2 s" style note for a routine action that waits before it runs. */
export function delayLabel(seconds: number | undefined, first: boolean): string | null {
  if (seconds === undefined || seconds <= 0) {
    return null;
  }
  const length = seconds % 60 === 0 && seconds >= 60 ? `${seconds / 60} min` : `${seconds} s`;
  return first ? `after ${length}` : `${length} after the previous action`;
}
