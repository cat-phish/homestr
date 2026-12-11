import { useState } from 'react';

import type { Room } from '@/types';

interface Props {
  room: Room | undefined;
  busy: boolean;
  onSave: (name: string, floor: string) => void;
  onCancel: () => void;
}

export function RoomForm({ room, busy, onSave, onCancel }: Props) {
  const [name, setName] = useState(room?.name ?? '');
  const [floor, setFloor] = useState(room?.floor ?? '');

  return (
    <form
      className="room-form"
      onSubmit={(event) => {
        event.preventDefault();
        if (name.trim()) onSave(name.trim(), floor.trim());
      }}
    >
      <label>
        Room name
        <input
          required
          maxLength={100}
          value={name}
          onChange={(event) => setName(event.target.value)}
        />
      </label>
      <label>
        Floor label (optional)
        <input maxLength={100} value={floor} onChange={(event) => setFloor(event.target.value)} />
      </label>
      <button type="submit" disabled={busy || !name.trim()}>
        Save room
      </button>
      <button type="button" disabled={busy} onClick={onCancel}>
        Cancel
      </button>
    </form>
  );
}
