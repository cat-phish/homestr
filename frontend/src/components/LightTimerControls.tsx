import { useEffect, useState } from 'react';

import { api, ApiError } from '@/api/client';
import type { LightTimer } from '@/types';

interface LightTimerControlsProps {
  deviceId: string;
  timer: LightTimer | undefined;
  unavailable: boolean;
  canCancel: boolean;
  onUpdate: (previous: LightTimer | undefined, updated: LightTimer) => void;
}

const outcomes = {
  CLAIMED: 'Turning off…',
  CANCELLED: 'Timer cancelled.',
  SUCCEEDED: 'Turned off by timer.',
  FAILED: 'Timer could not turn off the light.',
  MISSED: 'Timer missed while the hub was offline.',
  UNKNOWN: 'Timer outcome unknown after hub restart.',
};

export function LightTimerControls({
  deviceId,
  timer,
  unavailable,
  canCancel,
  onUpdate,
}: LightTimerControlsProps) {
  const [editing, setEditing] = useState(false);
  const [minutes, setMinutes] = useState('5');
  const [saving, setSaving] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const active = timer?.status === 'PENDING' || timer?.status === 'CLAIMED';
  const disabled = unavailable || saving;

  const save = async (request: () => Promise<LightTimer>): Promise<void> => {
    setSaving(true);
    setError(null);
    try {
      onUpdate(timer, await request());
      setEditing(false);
    } catch (cause) {
      setError(cause instanceof ApiError ? cause.message : 'Could not update the timer.');
    } finally {
      setSaving(false);
    }
  };

  return (
    <div className="device-card__timer">
      {timer?.status === 'PENDING' ? (
        <>
          <Countdown deadline={timer.deadline} />
          {canCancel && (
            <button
              type="button"
              disabled={disabled}
              onClick={() => void save(() => api.cancelLightTimer(deviceId, timer.id))}
            >
              Cancel timer
            </button>
          )}
        </>
      ) : (
        timer && <span>{outcomes[timer.status]}</span>
      )}
      {!active &&
        (editing ? (
          <form
            className="device-card__timer"
            onSubmit={(event) => {
              event.preventDefault();
              void save(() => api.createLightTimer(deviceId, Number(minutes) * 60));
            }}
          >
            <label htmlFor={`timer-minutes-${deviceId}`}>Minutes</label>
            <input
              id={`timer-minutes-${deviceId}`}
              type="number"
              min={1}
              max={1440}
              step={1}
              required
              autoFocus
              value={minutes}
              disabled={disabled}
              onChange={(event) => setMinutes(event.target.value)}
            />
            <button type="submit" disabled={disabled}>
              Start timer
            </button>
            <button type="button" disabled={saving} onClick={() => setEditing(false)}>
              Close
            </button>
          </form>
        ) : (
          <button type="button" disabled={disabled} onClick={() => setEditing(true)}>
            Turn off in…
          </button>
        ))}
      {error && <span role="alert">{error}</span>}
    </div>
  );
}

function Countdown({ deadline }: { deadline: number }) {
  const [now, setNow] = useState(Date.now);
  useEffect(() => {
    const interval = window.setInterval(() => setNow(Date.now()), 1000);
    return () => window.clearInterval(interval);
  }, []);

  const total = Math.max(0, Math.ceil(deadline - now / 1000));
  const minutes = Math.floor(total / 60);
  const seconds = String(total % 60).padStart(2, '0');
  return <span role="timer">{total > 0 ? `Turns off in ${minutes}:${seconds}` : 'Timer due'}</span>;
}
