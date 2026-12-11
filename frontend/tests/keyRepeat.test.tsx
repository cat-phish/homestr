import { fireEvent, render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

import { suppressKeyRepeatActivation } from '@/utils/keyRepeat';

describe('suppressKeyRepeatActivation', () => {
  let stop: () => void;

  beforeEach(() => {
    stop = suppressKeyRepeatActivation();
  });

  afterEach(() => stop());

  it('lets the first Enter press click a button but cancels auto-repeats', () => {
    const onClick = vi.fn();
    render(<button onClick={onClick}>Run</button>);
    const button = screen.getByRole('button', { name: 'Run' });

    // fireEvent returns false when the event's default action was cancelled.
    expect(fireEvent.keyDown(button, { key: 'Enter' })).toBe(true);
    expect(fireEvent.keyDown(button, { key: 'Enter', repeat: true })).toBe(false);
    expect(fireEvent.keyDown(button, { key: 'Enter', repeat: true })).toBe(false);
  });

  it('also cancels repeated Space on buttons and Enter on summaries and links', () => {
    render(
      <>
        <button>Go</button>
        <details>
          <summary>More</summary>
        </details>
        <a href="#top">Top</a>
      </>,
    );

    expect(
      fireEvent.keyDown(screen.getByRole('button', { name: 'Go' }), { key: ' ', repeat: true }),
    ).toBe(false);
    expect(fireEvent.keyDown(screen.getByText('More'), { key: 'Enter', repeat: true })).toBe(false);
    expect(
      fireEvent.keyDown(screen.getByRole('link', { name: 'Top' }), { key: 'Enter', repeat: true }),
    ).toBe(false);
  });

  it('stops a held Enter from submitting a form again but still types repeated spaces', () => {
    render(
      <form>
        <input aria-label="Name" />
        <textarea aria-label="Notes" />
      </form>,
    );
    const input = screen.getByLabelText('Name');

    expect(fireEvent.keyDown(input, { key: 'Enter', repeat: true })).toBe(false);
    expect(fireEvent.keyDown(input, { key: ' ', repeat: true })).toBe(true);
    // A textarea needs Enter repeats to add new lines.
    expect(fireEvent.keyDown(screen.getByLabelText('Notes'), { key: 'Enter', repeat: true })).toBe(
      true,
    );
  });

  it('leaves other keys, plain text and real clicks alone', async () => {
    const onClick = vi.fn();
    render(
      <>
        <button onClick={onClick}>Run</button>
        <p>Plain text</p>
      </>,
    );

    expect(fireEvent.keyDown(screen.getByRole('button'), { key: 'a', repeat: true })).toBe(true);
    expect(fireEvent.keyDown(screen.getByText('Plain text'), { key: 'Enter', repeat: true })).toBe(
      true,
    );
    await userEvent.click(screen.getByRole('button'));
    expect(onClick).toHaveBeenCalledOnce();
  });

  it('stops listening once cleaned up', () => {
    stop();
    render(<button>Run</button>);

    expect(fireEvent.keyDown(screen.getByRole('button'), { key: 'Enter', repeat: true })).toBe(
      true,
    );
  });
});
