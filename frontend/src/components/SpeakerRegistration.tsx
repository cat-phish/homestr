import { useState } from 'react';

import { api, ApiError } from '@/api/client';
import type { Device } from '@/types';

interface Props {
  householdId: string;
  onDeviceRegistered: (device: Device) => void;
}

export function SpeakerRegistration({ householdId, onDeviceRegistered }: Props) {
  const [name, setName] = useState('Echo Dot 2');
  const [address, setAddress] = useState('');
  const [adding, setAdding] = useState(false);
  const [error, setError] = useState<string | null>(null);

  const addSpeaker = async (): Promise<void> => {
    setAdding(true);
    setError(null);
    try {
      const { registered } = await api.registerDevice({
        householdId,
        name: name.trim(),
        ipAddress: address.trim(),
        type: 'speaker',
        metadata: { driver: 'esphome' },
      });
      onDeviceRegistered(await api.getDevice(registered));
      setAddress('');
    } catch (cause) {
      setError(cause instanceof ApiError ? cause.message : 'Could not add the speaker');
    } finally {
      setAdding(false);
    }
  };

  return (
    <form
      className="speaker-registration"
      onSubmit={(event) => {
        event.preventDefault();
        if (!adding && name.trim() && address.trim()) void addSpeaker();
      }}
    >
      <label>
        Speaker name
        <input
          required
          maxLength={100}
          value={name}
          onChange={(event) => setName(event.target.value)}
          disabled={adding}
        />
      </label>
      <label>
        IP address or host
        <input
          required
          maxLength={45}
          value={address}
          onChange={(event) => setAddress(event.target.value)}
          disabled={adding}
        />
      </label>
      <button type="submit" disabled={adding || !name.trim() || !address.trim()}>
        {adding ? 'Connecting…' : 'Add speaker'}
      </button>
      {error && <p role="alert">{error}</p>}
    </form>
  );
}
