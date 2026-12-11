import { useState } from 'react';

import { api, ApiError } from '@/api/client';
import type { Device, DeviceActivity as ActivityEntry } from '@/types';
import { commandLabel } from '@/utils/commandLabel';

function actorLabel(event: ActivityEntry): string {
  if (event.actorType === 'RULE') {
    return event.actorName ? `Routine “${event.actorName}”` : 'Routine';
  }
  if (event.actorType === 'USER') {
    return event.actorName ?? 'User';
  }
  return 'System';
}

export function DeviceActivity({ device }: { device: Device }) {
  const [open, setOpen] = useState(false);
  const [entries, setEntries] = useState<ActivityEntry[]>([]);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState<string | null>(null);

  const load = async (): Promise<void> => {
    setLoading(true);
    setError(null);
    try {
      setEntries(await api.getDeviceActivity(device.id));
    } catch (cause) {
      setError(cause instanceof ApiError ? cause.message : 'Could not load device activity');
    } finally {
      setLoading(false);
    }
  };

  return (
    <div className="device-activity">
      <button
        type="button"
        aria-label={`Activity for ${device.name}`}
        aria-expanded={open}
        aria-controls={`activity-${device.id}`}
        onClick={() => {
          setOpen(!open);
          if (!open && !loading) {
            void load();
          }
        }}
      >
        {open ? 'Hide activity' : 'Activity'}
      </button>
      <div id={`activity-${device.id}`} hidden={!open}>
        {open && (
          <>
            {error !== null && <p role="alert">{error}</p>}
            {loading && <p role="status">Loading activity…</p>}
            {!loading && error === null && entries.length === 0 && <p>No activity yet.</p>}
            {entries.length > 0 && (
              // Scrollable regions need to be focusable so keyboard users can reach older entries.
              <div
                className="device-activity__scroll"
                role="region"
                aria-label={`Activity history for ${device.name}`}
                tabIndex={0}
              >
                <ul>
                  {entries.map((event) => {
                    const time = new Date(event.occurredAt * 1000);
                    return (
                      <li key={event.id}>
                        {commandLabel(event.command)} · {event.succeeded ? 'Succeeded' : 'Failed'} ·{' '}
                        {actorLabel(event)}
                        <br />
                        <time dateTime={time.toISOString()}>{time.toLocaleString()}</time>
                      </li>
                    );
                  })}
                </ul>
              </div>
            )}
            <button type="button" disabled={loading} onClick={() => void load()}>
              Refresh activity
            </button>
          </>
        )}
      </div>
    </div>
  );
}
