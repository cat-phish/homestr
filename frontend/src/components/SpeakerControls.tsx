import { useId, useState } from 'react';

import type { SmartSpeaker } from '@/types';

interface Props {
  speaker: SmartSpeaker;
  disabled: boolean;
  onCommand: (deviceId: string, command: string, params?: Record<string, unknown>) => void;
}

export function SpeakerControls({ speaker, disabled, onCommand }: Props) {
  const volumeId = useId();
  const [draftVolume, setDraftVolume] = useState<string | null>(null);
  const unavailable = disabled || !speaker.connected;
  const command = (name: string): void => onCommand(speaker.id, name);

  if (speaker.driver !== 'esphome') {
    const playing = speaker.playbackState === 'PLAYING';
    return (
      <>
        <button
          type="button"
          disabled={unavailable}
          onClick={() => command(playing ? 'pause' : 'play')}
        >
          {playing ? 'Pause' : 'Play'}
        </button>
        <label htmlFor={volumeId}>Volume</label>
        <input
          id={volumeId}
          type="range"
          min={0}
          max={100}
          value={speaker.volume}
          disabled={unavailable}
          onChange={(event) =>
            onCommand(speaker.id, 'setVolume', { level: Number(event.target.value) })
          }
        />
      </>
    );
  }

  return (
    <>
      {speaker.status !== 'ONLINE' || !speaker.connected ? (
        <p>Speaker offline</p>
      ) : (
        <p>
          {speaker.playbackState[0] + speaker.playbackState.slice(1).toLowerCase()} ·{' '}
          {speaker.volume}% volume{speaker.muted ? ' · Muted' : ''}
        </p>
      )}
      <button type="button" disabled={unavailable} onClick={() => command('play')}>
        Play test sound
      </button>
      <div className="speaker-controls__actions">
        <button
          type="button"
          disabled={unavailable || !speaker.supportsPause || speaker.playbackState !== 'PLAYING'}
          onClick={() => command('pause')}
        >
          Pause
        </button>
        <button
          type="button"
          disabled={unavailable || !speaker.supportsResume || speaker.playbackState !== 'PAUSED'}
          onClick={() => command('resume')}
        >
          Resume
        </button>
        <button
          type="button"
          disabled={unavailable || !speaker.supportsStop || speaker.playbackState === 'STOPPED'}
          onClick={() => command('stop')}
        >
          Stop
        </button>
        <button
          type="button"
          disabled={unavailable || !speaker.supportsMute}
          onClick={() => command(speaker.muted ? 'unmute' : 'mute')}
        >
          {speaker.muted ? 'Unmute' : 'Mute'}
        </button>
      </div>
      {!unavailable && (!speaker.supportsPause || !speaker.supportsResume) && (
        <small>Pause and resume depend on the speaker firmware.</small>
      )}
      <form
        className="speaker-controls__actions"
        onSubmit={(event) => {
          event.preventDefault();
          if (unavailable || draftVolume === null || draftVolume === '') return;
          onCommand(speaker.id, 'setVolume', { level: Number(draftVolume) });
          setDraftVolume(null);
        }}
      >
        <label htmlFor={volumeId}>Volume (%)</label>
        <input
          id={volumeId}
          type="number"
          min={0}
          max={100}
          step={1}
          required
          value={draftVolume ?? speaker.volume}
          disabled={unavailable}
          onChange={(event) => setDraftVolume(event.target.value)}
        />
        <button type="submit" disabled={unavailable || draftVolume === null}>
          Set volume
        </button>
      </form>
    </>
  );
}
