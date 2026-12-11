import { useState } from 'react';

import { api, ApiError } from '@/api/client';
import type { LightGroup, LightGroupOutcome } from '@/types';

interface LightGroupControlProps {
  group: LightGroup;
  location: string;
}

export function LightGroupControl({ group, location }: LightGroupControlProps) {
  const [busy, setBusy] = useState(false);
  const [results, setResults] = useState<LightGroupOutcome[] | null>(null);
  const [error, setError] = useState('');

  async function turnOff(): Promise<void> {
    setBusy(true);
    setResults(null);
    setError('');
    try {
      const outcome = await api.turnOffLightGroup(group);
      setResults(outcome.results);
    } catch (cause) {
      setError(cause instanceof ApiError ? cause.message : 'Could not turn off the lights.');
    } finally {
      setBusy(false);
    }
  }

  const failures = results?.filter((result) => !result.ok) ?? [];
  return (
    <div>
      <button
        type="button"
        aria-label={`All lights off ${location}`}
        disabled={busy}
        onClick={() => void turnOff()}
      >
        All lights off
      </button>
      <div role="status">
        {busy && 'Turning lights off…'}
        {error}
        {results && (
          <>
            {results.length === 0
              ? 'No lights in this group.'
              : `${results.length - failures.length} of ${results.length} lights turned off.`}
            {failures.length > 0 && (
              <ul>
                {failures.map(({ deviceId, name, error }) => (
                  <li key={deviceId}>
                    {name}: {error ?? 'Command failed'}
                  </li>
                ))}
              </ul>
            )}
          </>
        )}
      </div>
    </div>
  );
}
