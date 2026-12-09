import { useCallback, useEffect, useRef, useState } from 'react';

import { api, ApiError } from '@/api/client';
import { subscribe } from '@/api/websocket';
import { DeviceCard } from '@/components/DeviceCard';
import { DeviceDiscovery } from '@/components/DeviceDiscovery';
import { RuleForm } from '@/components/RuleForm';
import { SpeakerRegistration } from '@/components/SpeakerRegistration';
import { nextRunLabel, stateTriggerLabel } from '@/utils/triggers';
import { isSpeaker } from '@/types';
import type { AutomationRule, Device, ServerEvent, User } from '@/types';

interface Props {
  user: User;
}

export function Dashboard({ user }: Props) {
  const [devices, setDevices] = useState<Device[]>([]);
  const [rules, setRules] = useState<AutomationRule[]>([]);
  const [householdId, setHouseholdId] = useState<string>('');
  const [error, setError] = useState<string | null>(null);

  const [message, setMessage] = useState<string | null>(null);
  const [creating, setCreating] = useState(false);
  const [discoveringDevices, setDiscoveringDevices] = useState(false);
  const [loading, setLoading] = useState(true);
  const [stale, setStale] = useState(false);
  const [pendingRule, setPendingRule] = useState<string | null>(null);
  const [speakersPage, setSpeakersPage] = useState(() => window.location.hash === '#speakers');
  const [addingSpeaker, setAddingSpeaker] = useState(false);
  const [pendingSpeakers, setPendingSpeakers] = useState<Set<string>>(new Set());
  const speakerCommands = useRef(new Set<string>());
  const liveSpeakers = useRef(new Map<string, Device>());
  const ruleBusy = useRef(false);

  const replaceDevice = useCallback((updated: Device): void => {
    setDevices((current) => current.map((device) => (device.id === updated.id ? updated : device)));
  }, []);

  useEffect(() => {
    let cancelled = false;
    let liveSnapshotReceived = false;

    api
      .getDashboard()
      .then((dashboard) => {
        if (!cancelled && !liveSnapshotReceived) {
          setHouseholdId(dashboard.householdId);
          setDevices(dashboard.devices);
          setRules(dashboard.rules);
          setLoading(false);
        }
      })
      .catch(() => {
        if (!cancelled && !liveSnapshotReceived) {
          setError('Could not load the dashboard');
          setLoading(false);
        }
      });

    // Live updates: the hub pushes a frame whenever any device changes state,
    // including changes made by automation rules or another client. A lost
    // connection leaves the shown state unverified until the hub's next snapshot,
    // which it sends on every (re)connect.
    const unsubscribe = subscribe(
      (event: ServerEvent) => {
        if (cancelled) {
          return;
        }
        if (event.type === 'snapshot') {
          liveSnapshotReceived = true;
          liveSpeakers.current = new Map(
            event.payload.devices.filter(isSpeaker).map((speaker) => [speaker.id, speaker]),
          );
          setLoading(false);
          setStale(false);
          setHouseholdId(event.payload.householdId);
          setDevices(event.payload.devices);
          setRules(event.payload.rules);
        } else if (event.type === 'device_state') {
          if (isSpeaker(event.device)) {
            liveSpeakers.current.set(event.device.id, event.device);
          }
          replaceDevice(event.device);
        }
      },
      {
        onReconnecting: () => {
          if (!cancelled) {
            setStale(true);
          }
        },
      },
    );

    return () => {
      cancelled = true;
      unsubscribe();
    };
  }, [replaceDevice]);

  useEffect(() => {
    const navigate = () => {
      setSpeakersPage(window.location.hash === '#speakers');
      setDiscoveringDevices(false);
      setAddingSpeaker(false);
    };
    window.addEventListener('hashchange', navigate);
    return () => window.removeEventListener('hashchange', navigate);
  }, []);

  const handleCommand = useCallback(
    (deviceId: string, command: string, params: Record<string, unknown> = {}): void => {
      setError(null);
      api
        .sendCommand(deviceId, command, params)
        .then(replaceDevice)
        .catch((cause: unknown) =>
          setError(cause instanceof ApiError ? cause.message : `Command ${command} failed`),
        );
    },
    [replaceDevice],
  );

  const handleSpeakerCommand = useCallback(
    async (
      deviceId: string,
      command: string,
      params: Record<string, unknown> = {},
    ): Promise<void> => {
      if (speakerCommands.current.has(deviceId)) return;
      speakerCommands.current.add(deviceId);
      setPendingSpeakers(new Set(speakerCommands.current));
      setError(null);
      const beforeCommand = liveSpeakers.current.get(deviceId);
      try {
        const updated = await api.sendCommand(deviceId, command, params);
        if (liveSpeakers.current.get(deviceId) === beforeCommand) {
          replaceDevice(updated);
        }
      } catch (cause) {
        setError(cause instanceof ApiError ? cause.message : `Command ${command} failed`);
        // A rejected command can still carry a newer state or mark the speaker offline.
        if (cause instanceof ApiError && cause.status === 409) {
          const beforeRead = liveSpeakers.current.get(deviceId);
          await api
            .getDevice(deviceId)
            .then((updated) => {
              if (liveSpeakers.current.get(deviceId) === beforeRead) {
                replaceDevice(updated);
              }
            })
            .catch(() => {});
        }
      } finally {
        speakerCommands.current.delete(deviceId);
        setPendingSpeakers(new Set(speakerCommands.current));
      }
    },
    [replaceDevice],
  );

  const handleRename = useCallback(
    (deviceId: string, name: string): void => {
      api
        .renameDevice(deviceId, name)
        .then(replaceDevice)
        .catch((cause: unknown) =>
          setError(cause instanceof ApiError ? cause.message : 'Could not rename the device'),
        );
    },
    [replaceDevice],
  );

  const handleRemove = useCallback((deviceId: string, bridge?: boolean): void => {
    api
      .unregisterDevice(deviceId)
      .then(async () => {
        setDevices((current) => current.filter((device) => device.id !== deviceId));
        if (bridge) {
          const dashboard = await api.getDashboard();
          setDevices(dashboard.devices);
        }
      })
      .catch((cause: unknown) =>
        setError(cause instanceof ApiError ? cause.message : 'Could not remove the device'),
      );
  }, []);

  const adminActions =
    user.role === 'admin' ? { onRename: handleRename, onRemove: handleRemove } : {};

  const handleToggleRule = async (rule: AutomationRule): Promise<void> => {
    if (ruleBusy.current) {
      return;
    }
    ruleBusy.current = true;
    setPendingRule(rule.id);
    setError(null);
    setMessage(null);
    try {
      const { enabled } = await api.setRuleEnabled(rule.id, !rule.enabled);
      setRules((current) =>
        current.map((entry) => (entry.id === rule.id ? { ...entry, enabled } : entry)),
      );
    } catch (cause) {
      setError(cause instanceof ApiError ? cause.message : `Could not toggle routine ${rule.name}`);
    } finally {
      ruleBusy.current = false;
      setPendingRule(null);
    }
  };

  const handleRunRule = async (rule: AutomationRule): Promise<void> => {
    if (ruleBusy.current || !rule.enabled) {
      return;
    }
    ruleBusy.current = true;
    setPendingRule(rule.id);
    setError(null);
    setMessage(null);
    try {
      await api.triggerRule(rule.id);
    } catch (cause) {
      setError(cause instanceof ApiError ? cause.message : `Could not run routine ${rule.name}`);
      ruleBusy.current = false;
      setPendingRule(null);
      return;
    }
    try {
      const dashboard = await api.getDashboard();
      setDevices(dashboard.devices);
      setRules(dashboard.rules);
      setMessage('Routine triggered. Review the device states above.');
    } catch {
      setError(
        'Routine triggered, but device states could not be refreshed. Refresh the dashboard to check them.',
      );
    } finally {
      ruleBusy.current = false;
      setPendingRule(null);
    }
  };

  const handleSavedRule = (rule: AutomationRule): void => {
    setRules((current) => [...current.filter((entry) => entry.id !== rule.id), rule]);
    setCreating(false);
    setError(null);
    setMessage(
      rule.triggerType === 'MANUAL'
        ? 'Routine saved. Use Run to trigger it.'
        : 'Routine saved. It will run automatically when its trigger matches.',
    );
  };

  const handleDeviceRegistered = (device: Device): void => {
    setDevices((current) =>
      current.some((entry) => entry.id === device.id) ? current : [...current, device],
    );
    setAddingSpeaker(false);
    setError(null);
    setMessage(`Device "${device.name}" registered successfully.`);
  };

  const visibleDevices = speakersPage ? devices.filter(isSpeaker) : devices;
  const routineDevices = devices.filter(
    (device) => device.type !== 'generic' || device.driver !== 'hue-bridge',
  );

  return (
    <main className="dashboard">
      <nav className="dashboard__navigation" aria-label="HomeStr">
        <a href="#devices" aria-current={speakersPage ? undefined : 'page'}>
          Devices
        </a>
        <a href="#speakers" aria-current={speakersPage ? 'page' : undefined}>
          Speakers
        </a>
      </nav>
      <h2>{speakersPage ? 'Speakers' : 'Devices'}</h2>
      {error !== null && <p role="alert">{error}</p>}
      {message !== null && <p role="status">{message}</p>}
      {loading && <p role="status">Loading dashboard…</p>}
      {stale && (
        <p role="status" className="dashboard__connection">
          Reconnecting to the hub… Device states may be outdated.
        </p>
      )}
      <div className="dashboard__devices-header">
        {visibleDevices.length === 0 ? (
          !loading && (
            <p>{speakersPage ? 'No speakers registered yet.' : 'No devices registered yet.'}</p>
          )
        ) : (
          <section className="dashboard__devices">
            {visibleDevices.map((device) => (
              <DeviceCard
                key={device.id}
                device={device}
                stale={stale}
                pending={pendingSpeakers.has(device.id)}
                onCommand={
                  isSpeaker(device) && device.driver === 'esphome'
                    ? handleSpeakerCommand
                    : handleCommand
                }
                {...adminActions}
              />
            ))}
          </section>
        )}
        <button
          type="button"
          className="dashboard__add-device-btn"
          onClick={() =>
            speakersPage ? setAddingSpeaker(!addingSpeaker) : setDiscoveringDevices(true)
          }
          disabled={loading || user.role !== 'admin'}
          hidden={user.role !== 'admin'}
        >
          {speakersPage ? (addingSpeaker ? 'Cancel' : '+ Add Speaker') : 'Scan for devices'}
        </button>
      </div>

      {speakersPage && addingSpeaker && householdId && (
        <SpeakerRegistration
          householdId={householdId}
          onDeviceRegistered={handleDeviceRegistered}
        />
      )}

      {discoveringDevices && householdId && (
        <DeviceDiscovery
          householdId={householdId}
          registeredDeviceIds={new Set(devices.map((device) => device.id))}
          onBridgePaired={(dashboard) => {
            setDevices(dashboard.devices);
            setRules(dashboard.rules);
            setMessage('Hue bridge authorized.');
          }}
          onDeviceRegistered={handleDeviceRegistered}
          onClose={() => setDiscoveringDevices(false)}
        />
      )}

      {!speakersPage && (
        <section aria-labelledby="routines-title" className="dashboard__routines">
          <div className="dashboard__section-heading">
            <h2 id="routines-title">Automation routines</h2>
            {!creating && (
              <button
                type="button"
                disabled={loading || routineDevices.length === 0 || pendingRule !== null}
                onClick={() => {
                  setCreating(true);
                  setMessage(null);
                }}
              >
                New routine
              </button>
            )}
          </div>
          {!loading && routineDevices.length === 0 && (
            <p>Add a device before creating a routine.</p>
          )}
          {creating && (
            <RuleForm
              devices={routineDevices}
              onSaved={handleSavedRule}
              onCancel={() => setCreating(false)}
            />
          )}
          {!loading && rules.length === 0 && <p>No routines yet.</p>}
          <ul className="dashboard__rules">
            {rules.map((rule) => (
              <li key={rule.id}>
                <div className="routine-summary">
                  <strong>{rule.name}</strong>
                  <small>
                    {rule.triggerType === 'MANUAL'
                      ? 'Manual'
                      : rule.triggerType === 'SCHEDULE'
                        ? 'Scheduled'
                        : 'Device state'}{' '}
                    · {rule.actions.length} {rule.actions.length === 1 ? 'action' : 'actions'} ·{' '}
                    {rule.enabled ? 'Enabled' : 'Disabled'}
                  </small>
                  {rule.triggerType === 'SCHEDULE' && <small>{nextRunLabel(rule)}</small>}
                  {rule.triggerType === 'DEVICE_STATE' && (
                    <small>{stateTriggerLabel(rule, devices)}</small>
                  )}
                </div>
                <div className="routine-buttons">
                  {rule.triggerType === 'MANUAL' && (
                    <button
                      type="button"
                      aria-label={`Run ${rule.name}`}
                      disabled={!rule.enabled || pendingRule !== null}
                      onClick={() => void handleRunRule(rule)}
                    >
                      Run
                    </button>
                  )}
                  <button
                    type="button"
                    aria-label={`${rule.enabled ? 'Disable' : 'Enable'} ${rule.name}`}
                    disabled={pendingRule !== null}
                    onClick={() => void handleToggleRule(rule)}
                  >
                    {pendingRule === rule.id ? 'Working…' : rule.enabled ? 'Disable' : 'Enable'}
                  </button>
                </div>
              </li>
            ))}
          </ul>
        </section>
      )}
    </main>
  );
}
