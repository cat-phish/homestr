const ACTIVATION_KEYS = new Set(['Enter', ' ']);

/** Elements a held Enter or Space would click over and over. */
const CLICKABLE = 'button, summary, a[href], [role="button"]';

function activates(target: EventTarget | null, key: string): boolean {
  if (!(target instanceof Element)) {
    return false;
  }
  // Enter in a single-line field submits its form. Space there is just a typed space.
  if (key === 'Enter' && target instanceof HTMLInputElement) {
    return true;
  }
  return target.closest(CLICKABLE) !== null;
}

/**
 * Browsers re-fire a button's click for every auto-repeated Enter keydown, so
 * holding the key on "Run" would run the routine again and again. Cancelling the
 * repeats leaves the first press, and mouse and touch clicks, untouched.
 * Returns a function that removes the listener.
 */
export function suppressKeyRepeatActivation(): () => void {
  const onKeyDown = (event: KeyboardEvent): void => {
    if (event.repeat && ACTIVATION_KEYS.has(event.key) && activates(event.target, event.key)) {
      event.preventDefault();
    }
  };
  document.addEventListener('keydown', onKeyDown, true);
  return () => document.removeEventListener('keydown', onKeyDown, true);
}
