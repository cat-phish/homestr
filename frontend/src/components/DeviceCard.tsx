import { useState } from 'react';
import type { ReactNode } from 'react';

import { DeviceActivity } from '@/components/DeviceActivity';
import { SpeakerControls } from '@/components/SpeakerControls';
import { type Device, isLight, isSpeaker } from '@/types';

interface DeviceCardProps {
  device: Device;
  pinned?: boolean;
  onTogglePin?: () => void;
  /** True while the live connection is down, so the shown state may be out of date. */
  stale?: boolean;
  pending?: boolean;
  children?: ReactNode;
  /** Dispatches a command; the parent owns the optimistic/refresh behaviour. */
  onCommand: (deviceId: string, command: string, params?: Record<string, unknown>) => void;
  /** Admin only: omit to hide the Rename action. */
  onRename?: (deviceId: string, name: string) => void;
  /** Admin only: omit to hide the Remove action. Called after the user confirms. */
  onRemove?: (deviceId: string, bridge?: boolean) => void;
}

export function DeviceCard({
  device,
  pinned = false,
  onTogglePin,
  stale = false,
  pending = false,
  children,
  onCommand,
  onRename,
  onRemove,
}: DeviceCardProps) {
  const bridge = device.type === 'generic' && device.driver === 'hue-bridge';
  const offline = device.status !== 'ONLINE';
  const [renaming, setRenaming] = useState(false);
  const [draft, setDraft] = useState(device.name);

  const saveName = (): void => {
    const name = draft.trim();
    if (name.length > 0 && onRename) {
      if (name !== device.name) {
        onRename(device.id, name);
      }
      setRenaming(false);
    }
  };

  const confirmRemove = (): void => {
    const consequence = bridge
      ? 'Its lights go offline until the bridge is added again. Routines keep their light references.'
      : 'Routines that use it lose those actions.';
    if (onRemove && window.confirm(`Remove "${device.name}"? ${consequence}`)) {
      if (bridge) {
        onRemove(device.id, true);
      } else {
        onRemove(device.id);
      }
    }
  };

  return (
    <article
      className="device-card"
      id={`device-${device.id}`}
      tabIndex={-1}
      aria-label={device.name}
      data-status={device.status}
      data-stale={stale ? 'true' : undefined}
    >
      <header>
        <h3>{device.name}</h3>
        <span className="status-badge device-card__status">{device.status.toLowerCase()}</span>
      </header>
      {stale && <small className="device-card__stale">May be outdated</small>}

      <div className="device-card__controls" aria-busy={pending || undefined}>
        <div className="device-card__actions">
          {!bridge && (!isSpeaker(device) || device.driver !== 'esphome') && (
            <button
              type="button"
              className={device.powerOn ? undefined : 'button--primary'}
              disabled={offline}
              onClick={() => onCommand(device.id, device.powerOn ? 'turnOff' : 'turnOn')}
            >
              {device.powerOn ? 'Turn off' : 'Turn on'}
            </button>
          )}
          {onTogglePin && (
            <button
              type="button"
              aria-label={`${pinned ? 'Unpin' : 'Pin'} device ${device.name}`}
              onClick={onTogglePin}
            >
              {pinned ? 'Unpin' : 'Pin'}
            </button>
          )}
        </div>

        {isLight(device) && (
          <>
            <div className="device-card__control-heading">
              <label htmlFor={`brightness-${device.id}`}>Brightness</label>
              <span aria-hidden="true">{device.brightness}%</span>
            </div>
            <input
              id={`brightness-${device.id}`}
              type="range"
              min={0}
              max={100}
              step={1}
              value={device.brightness}
              disabled={offline}
              onChange={(event) =>
                onCommand(device.id, 'setBrightness', { level: Number(event.target.value) })
              }
            />
            <div className="device-card__control-heading">
              <label htmlFor={`color-${device.id}`}>Colour</label>
              <input
                id={`color-${device.id}`}
                type="color"
                value={device.color}
                disabled={offline}
                onChange={(event) =>
                  onCommand(device.id, 'setColor', { color: event.target.value })
                }
              />
            </div>
          </>
        )}

        {isSpeaker(device) && (
          <SpeakerControls
            speaker={device}
            disabled={offline || stale || pending}
            onCommand={onCommand}
          />
        )}
      </div>

      {children}
      <dl className="device-card__metadata">
        <div>
          <dt>Type</dt>
          <dd>{bridge ? 'Hue bridge' : device.type}</dd>
        </div>
        <div>
          <dt>Address</dt>
          <dd>{device.ipAddress}</dd>
        </div>
      </dl>
      {(onRename !== undefined || onRemove !== undefined) && (
        <div className="device-card__admin">
          {renaming ? (
            <form
              className="device-card__rename"
              onSubmit={(event) => {
                event.preventDefault();
                saveName();
              }}
            >
              <label htmlFor={`name-${device.id}`}>Name</label>
              <input
                id={`name-${device.id}`}
                type="text"
                value={draft}
                maxLength={100}
                autoFocus
                onChange={(event) => setDraft(event.target.value)}
              />
              <button type="submit" disabled={draft.trim().length === 0}>
                Save
              </button>
              <button type="button" onClick={() => setRenaming(false)}>
                Cancel
              </button>
            </form>
          ) : (
            <>
              {onRename !== undefined && (
                <button
                  type="button"
                  aria-label={`Rename ${device.name}`}
                  onClick={() => {
                    setDraft(device.name);
                    setRenaming(true);
                  }}
                >
                  Rename
                </button>
              )}
              {onRemove !== undefined && (
                <button
                  type="button"
                  className="button--danger"
                  aria-label={`Remove ${device.name}`}
                  onClick={confirmRemove}
                >
                  Remove
                </button>
              )}
            </>
          )}
        </div>
      )}
      <DeviceActivity device={device} />
    </article>
  );
}
