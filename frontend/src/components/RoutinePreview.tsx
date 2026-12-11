import type { AutomationRule, Device } from '@/types';
import { delayLabel } from '@/utils/actionDelay';
import { commandLabel } from '@/utils/commandLabel';

interface Props {
  rule: AutomationRule;
  devices: Device[];
  stale: boolean;
}

export function RoutinePreview({ rule, devices, stale }: Props) {
  return (
    <section
      id={`preview-${rule.id}`}
      className="routine-outcome routine-preview"
      aria-label={`Preview ${rule.name}`}
    >
      <p>Device states come from the dashboard snapshot and may change before you run.</p>
      <ol>
        {rule.actions.map((action, index) => {
          const device = devices.find((entry) => entry.id === action.deviceId);
          return (
            <li key={index}>
              <strong>{device?.name ?? action.deviceId}</strong> · {commandLabel(action.command)}
              {Object.entries(action.params ?? {}).map(([name, value]) => (
                <span key={name}>
                  {' · '}
                  {commandLabel(name)}: {typeof value === 'string' ? value : JSON.stringify(value)}
                </span>
              ))}
              {delayLabel(action.delaySeconds, index === 0) !== null && (
                <span> · {delayLabel(action.delaySeconds, index === 0)}</span>
              )}
              <div>
                {device ? (
                  <>
                    {device.powerOn ? 'On' : 'Off'}
                    {device.type === 'light' &&
                      ` · Brightness ${device.brightness}% · Color ${device.color}`}
                    {device.type === 'speaker' && (
                      <>
                        {' · '}
                        {commandLabel(device.playbackState)} · Volume {device.volume}%
                        {device.muted && ' · Muted'}
                        {device.currentTrack && ` · ${device.currentTrack}`}
                      </>
                    )}
                    {device.status === 'OFFLINE' && ' · Offline'}
                    {device.status === 'ERROR' && ' · Device error'}
                    {device.type === 'speaker' && !device.connected && ' · Disconnected'}
                    {stale && ' · May be outdated'}
                  </>
                ) : (
                  'Missing device'
                )}
              </div>
            </li>
          );
        })}
      </ol>
    </section>
  );
}
