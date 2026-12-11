import { useCallback, useEffect, useRef, useState } from 'react';

import { api, ApiError } from '@/api/client';
import { subscribe } from '@/api/websocket';
import { DeviceCard } from '@/components/DeviceCard';
import { DeviceDiscovery } from '@/components/DeviceDiscovery';
import { LightGroupControl } from '@/components/LightGroupControl';
import { LightTimerControls } from '@/components/LightTimerControls';
import { RoomForm } from '@/components/RoomForm';
import { RuleForm } from '@/components/RuleForm';
import { RoutineHistory, RuleActionResults } from '@/components/RoutineHistory';
import { RoutinePreview } from '@/components/RoutinePreview';
import {
  conditionLabel,
  nextRunLabel,
  solarScheduleLabel,
  timerLabel,
  stateTriggerLabel,
} from '@/utils/triggers';
import { isLight, isSpeaker } from '@/types';
import type {
  AutomationRule,
  Device,
  LightTimer,
  Room,
  RoomLayout,
  RuleRun,
  ServerEvent,
  User,
} from '@/types';

interface Props {
  user: User;
}

interface Pins {
  devices: string[];
  rules: string[];
}

function readPinIds(value: unknown): string[] {
  return Array.isArray(value)
    ? [...new Set(value.filter((id): id is string => typeof id === 'string' && id.length > 0))]
    : [];
}

function readPins(key: string): Pins {
  try {
    const stored = localStorage.getItem(key);
    const value: unknown = stored ? JSON.parse(stored) : null;
    if (typeof value === 'object' && value !== null) {
      return {
        devices: readPinIds('devices' in value ? value.devices : undefined),
        rules: readPinIds('rules' in value ? value.rules : undefined),
      };
    }
  } catch {
    // A damaged preference or blocked storage is equivalent to no saved pins.
  }
  return { devices: [], rules: [] };
}

export function Dashboard({ user }: Props) {
  return <AccountDashboard key={user.id} user={user} />;
}

function AccountDashboard({ user }: Props) {
  const pinKey = `homestr:pins:${user.id}`;
  const [pins, setPins] = useState(() => readPins(pinKey));
  const [devices, setDevices] = useState<Device[]>([]);
  const [rules, setRules] = useState<AutomationRule[]>([]);
  const [lightTimers, setLightTimers] = useState<LightTimer[] | null>(null);
  const [rooms, setRooms] = useState<Room[] | null>(null);
  const [roomEditor, setRoomEditor] = useState<Room | 'new' | null>(null);
  const [pendingRoom, setPendingRoom] = useState(false);
  const roomSnapshot = useRef(0);
  const [householdId, setHouseholdId] = useState<string>('');
  const [error, setError] = useState<string | null>(null);

  const [message, setMessage] = useState<string | null>(null);
  const [editor, setEditor] = useState<AutomationRule | 'new' | null>(null);
  const [previewId, setPreviewId] = useState<string | null>(null);
  const [lastRun, setLastRun] = useState<{ ruleId: string; result: RuleRun } | null>(null);
  const [discoveringDevices, setDiscoveringDevices] = useState(false);
  const [loading, setLoading] = useState(true);
  const [stale, setStale] = useState(false);
  const [pendingRule, setPendingRule] = useState<string | null>(null);
  const [pendingSpeakers, setPendingSpeakers] = useState<Set<string>>(new Set());
  const speakerCommands = useRef(new Set<string>());
  const liveSpeakers = useRef(new Map<string, Device>());
  const ruleBusy = useRef(false);

  useEffect(() => {
    if (!householdId) return;
    const currentPins = {
      devices: pins.devices.filter((id) => devices.some((device) => device.id === id)),
      rules: pins.rules.filter((id) => rules.some((rule) => rule.id === id)),
    };
    if (
      currentPins.devices.length !== pins.devices.length ||
      currentPins.rules.length !== pins.rules.length
    ) {
      setPins(currentPins);
    }
  }, [devices, rules, householdId, pins]);

  useEffect(() => {
    try {
      localStorage.setItem(pinKey, JSON.stringify(pins));
    } catch {
      // Pins remain available in memory when browser storage is blocked.
    }
  }, [pinKey, pins]);

  const togglePin = (kind: keyof Pins, id: string): void => {
    setPins((current) => ({
      ...current,
      [kind]: current[kind].includes(id)
        ? current[kind].filter((entry) => entry !== id)
        : [...current[kind], id],
    }));
  };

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
          setLightTimers(dashboard.lightTimers);
          setRooms(dashboard.rooms);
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
          setLightTimers(event.payload.lightTimers);
          roomSnapshot.current += 1;
          setRooms(event.payload.rooms);
          setRoomEditor((entry) =>
            entry &&
            entry !== 'new' &&
            event.payload.rooms &&
            !event.payload.rooms.some((room) => room.id === entry.id)
              ? null
              : entry,
          );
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

  const updateLightTimer = (previous: LightTimer | undefined, updated: LightTimer): void => {
    setLightTimers((current) => {
      if (!current || current.find((timer) => timer.deviceId === updated.deviceId) !== previous) {
        return current;
      }
      return [...current.filter((timer) => timer.deviceId !== updated.deviceId), updated];
    });
  };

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

  const handleRestartTimer = async (rule: AutomationRule): Promise<void> => {
    if (ruleBusy.current) {
      return;
    }
    ruleBusy.current = true;
    setPendingRule(rule.id);
    setError(null);
    setMessage(null);
    try {
      // Enabling an enabled timer restarts it. The hub owns the start time, so
      // read the rules back instead of guessing the new next run.
      await api.setRuleEnabled(rule.id, true);
      setRules((await api.getDashboard()).rules);
      setMessage(`Timer for ${rule.name} restarted.`);
    } catch (cause) {
      setError(cause instanceof ApiError ? cause.message : `Could not restart ${rule.name}`);
    } finally {
      ruleBusy.current = false;
      setPendingRule(null);
    }
  };

  const handleDeleteRule = async (rule: AutomationRule): Promise<void> => {
    if (ruleBusy.current || !window.confirm(`Delete routine "${rule.name}"?`)) {
      return;
    }
    ruleBusy.current = true;
    setPendingRule(rule.id);
    setError(null);
    setMessage(null);
    try {
      await api.deleteRule(rule.id);
      setRules((current) => current.filter((entry) => entry.id !== rule.id));
      setLastRun((current) => (current?.ruleId === rule.id ? null : current));
    } catch (cause) {
      setError(cause instanceof ApiError ? cause.message : `Could not delete routine ${rule.name}`);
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
      setLastRun(null);
      const result = await api.triggerRule(rule.id);
      setLastRun({ ruleId: rule.id, result });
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
    setRules((current) =>
      current.some((entry) => entry.id === rule.id)
        ? current.map((entry) => (entry.id === rule.id ? rule : entry))
        : [...current, rule],
    );
    setLastRun((current) => (current?.ruleId === rule.id ? null : current));
    setEditor(null);
    setError(null);
    setMessage(
      !rule.enabled
        ? 'Routine saved. It’s disabled.'
        : rule.triggerType === 'MANUAL'
          ? 'Routine saved. Use Run to trigger it.'
          : 'Routine saved. It will run automatically when its trigger matches.',
    );
  };

  const handleDeviceRegistered = (device: Device): void => {
    setDevices((current) =>
      current.some((entry) => entry.id === device.id) ? current : [...current, device],
    );
    setError(null);
    setMessage(`Device "${device.name}" registered successfully.`);
  };

  const changeRoomLayout = async (write: () => Promise<RoomLayout>): Promise<boolean> => {
    const before = roomSnapshot.current;
    setPendingRoom(true);
    setError(null);
    try {
      const layout = await write();
      if (roomSnapshot.current === before) setRooms(layout.rooms);
      return true;
    } catch (cause) {
      setError(cause instanceof ApiError ? cause.message : 'Could not save the room layout');
      return false;
    } finally {
      setPendingRoom(false);
    }
  };

  const availableRooms = [...(rooms ?? [])].sort((a, b) => a.name.localeCompare(b.name));
  const roomsByFloor = new Map<string | null, Room[]>();
  const deviceRooms = new Map<string, string>();
  for (const room of availableRooms) {
    const floor = roomsByFloor.get(room.floor) ?? [];
    floor.push(room);
    roomsByFloor.set(room.floor, floor);
    for (const deviceId of room.deviceIds) deviceRooms.set(deviceId, room.id);
  }
  const devicesByRoom = new Map<string | null, Device[]>();
  for (const device of devices) {
    const roomId = deviceRooms.get(device.id) ?? null;
    const group = devicesByRoom.get(roomId) ?? [];
    group.push(device);
    devicesByRoom.set(roomId, group);
  }
  const floors = [...roomsByFloor].sort(([a], [b]) =>
    a === null ? 1 : b === null ? -1 : a.localeCompare(b),
  );
  const canManageRooms = user.role === 'admin' && rooms !== null;

  const renderDevices = (group: Device[]) => (
    <div className="dashboard__devices">
      {group.map((device) => {
        const timer = lightTimers?.find((entry) => entry.deviceId === device.id);
        return (
          <DeviceCard
            key={device.id}
            device={device}
            pinned={pins.devices.includes(device.id)}
            onTogglePin={() => togglePin('devices', device.id)}
            stale={stale}
            pending={pendingSpeakers.has(device.id)}
            onCommand={
              isSpeaker(device) && device.driver === 'esphome'
                ? handleSpeakerCommand
                : handleCommand
            }
            {...adminActions}
          >
            {isLight(device) && (
              <LightTimerControls
                deviceId={device.id}
                timer={timer}
                unavailable={stale || lightTimers === null}
                canCancel={user.role === 'admin' || timer?.creatorId === user.id}
                onUpdate={updateLightTimer}
              />
            )}
            {canManageRooms && availableRooms.length > 0 && (
              <label className="device-card__room">
                Room
                <select
                  aria-label={`Room for ${device.name}`}
                  value={deviceRooms.get(device.id) ?? ''}
                  disabled={pendingRoom}
                  onChange={(event) => {
                    const roomId = event.target.value || null;
                    void changeRoomLayout(() => api.assignDeviceRoom(device.id, roomId));
                  }}
                >
                  <option value="">Unassigned</option>
                  {availableRooms.map((room) => (
                    <option key={room.id} value={room.id}>
                      {room.floor ? `${room.name} (${room.floor})` : room.name}
                    </option>
                  ))}
                </select>
              </label>
            )}
          </DeviceCard>
        );
      })}
    </div>
  );

  const routineDevices = devices.filter(
    (device) => device.type !== 'generic' || device.driver !== 'hue-bridge',
  );

  const pinnedDevices = devices.filter((device) => pins.devices.includes(device.id));
  const pinnedRules = rules.filter((rule) => pins.rules.includes(rule.id));

  return (
    <main className="dashboard">
      <div className="dashboard__overview">
        <h1>Home overview</h1>
        <nav aria-label="Dashboard sections">
          <a href="#devices-title">Devices</a>
          <a href="#routines-title">Routines</a>
        </nav>
      </div>
      {error !== null && <p role="alert">{error}</p>}
      {message !== null && (
        <p className="feedback" role="status">
          {message}
        </p>
      )}
      {loading && (
        <p className="feedback" role="status">
          Loading dashboard…
        </p>
      )}
      {stale && (
        <p role="status" className="dashboard__connection">
          Reconnecting to the hub… Device states may be outdated.
        </p>
      )}
      {(pinnedDevices.length > 0 || pinnedRules.length > 0) && (
        <section aria-labelledby="pinned-title" className="dashboard__pinned">
          <h2 id="pinned-title">Pinned</h2>
          <ul>
            {pinnedDevices.map((device) => (
              <li key={`device-${device.id}`}>
                <a href={`#device-${device.id}`}>{device.name}</a>
              </li>
            ))}
            {pinnedRules.map((rule) => (
              <li key={`routine-${rule.id}`}>
                <a href={`#routine-${rule.id}`}>{rule.name}</a>
              </li>
            ))}
          </ul>
        </section>
      )}
      <div className="dashboard__section-heading">
        <h2 id="devices-title">Devices</h2>
        {user.role === 'admin' && (
          <div className="section-actions">
            {canManageRooms && (
              <button
                type="button"
                disabled={pendingRoom || roomEditor !== null}
                onClick={() => setRoomEditor('new')}
              >
                New room
              </button>
            )}
            <button
              type="button"
              className="button--primary"
              onClick={() => setDiscoveringDevices(true)}
              disabled={loading}
            >
              Scan for devices
            </button>
          </div>
        )}
      </div>
      {canManageRooms && roomEditor === 'new' && (
        <RoomForm
          room={undefined}
          busy={pendingRoom}
          onCancel={() => setRoomEditor(null)}
          onSave={(name, floor) => {
            void changeRoomLayout(() => api.createRoom(name, floor)).then((saved) => {
              if (saved) setRoomEditor(null);
            });
          }}
        />
      )}
      <div className="dashboard__devices-header">
        {!loading && rooms === null && (
          <p className="feedback" role="status">
            Room layout unavailable.
          </p>
        )}
        {!loading && devices.length === 0 && (
          <p className="empty-state">No devices registered yet.</p>
        )}
        {floors.map(([floor, floorRooms]) => (
          <section
            key={floor === null ? 'no-floor' : `floor-${floor}`}
            className="dashboard__floor"
          >
            <div className="dashboard__section-heading">
              <h3>{floor ?? 'No floor'}</h3>
              {floor !== null && (
                <LightGroupControl group={{ floor }} location={`on floor ${floor}`} />
              )}
            </div>
            {floorRooms.map((room) => (
              <section
                key={room.id}
                aria-labelledby={`room-${room.id}`}
                className="dashboard__room"
              >
                <div className="dashboard__section-heading">
                  <h4 id={`room-${room.id}`}>{room.name}</h4>
                  <div className="room-actions">
                    <LightGroupControl group={{ roomId: room.id }} location={`in ${room.name}`} />
                    {canManageRooms && (
                      <>
                        <button
                          type="button"
                          disabled={pendingRoom || roomEditor !== null}
                          onClick={() => setRoomEditor(room)}
                        >
                          Edit room
                        </button>
                        <button
                          type="button"
                          className="button--danger"
                          disabled={pendingRoom || roomEditor !== null}
                          onClick={() => {
                            if (
                              window.confirm(
                                `Delete "${room.name}"? Its devices will move to Unassigned.`,
                              )
                            ) {
                              void changeRoomLayout(() => api.deleteRoom(room.id));
                            }
                          }}
                        >
                          Delete room
                        </button>
                      </>
                    )}
                  </div>
                </div>
                {canManageRooms && roomEditor !== 'new' && roomEditor?.id === room.id && (
                  <RoomForm
                    room={roomEditor}
                    busy={pendingRoom}
                    onCancel={() => setRoomEditor(null)}
                    onSave={(name, floorLabel) => {
                      void changeRoomLayout(() => api.updateRoom(room.id, name, floorLabel)).then(
                        (saved) => {
                          if (saved) setRoomEditor(null);
                        },
                      );
                    }}
                  />
                )}
                {renderDevices(devicesByRoom.get(room.id) ?? [])}
              </section>
            ))}
          </section>
        ))}
        {devicesByRoom.has(null) && (
          <section
            className="dashboard__floor"
            aria-label={rooms === null ? 'Devices' : 'Unassigned'}
          >
            {rooms !== null && <h3>Unassigned</h3>}
            {renderDevices(devicesByRoom.get(null) ?? [])}
          </section>
        )}
      </div>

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

      <section aria-labelledby="routines-title" className="dashboard__routines">
        <div className="dashboard__section-heading">
          <h2 id="routines-title">Automation routines</h2>
          {editor === null && (
            <button
              type="button"
              className="button--primary"
              disabled={loading || routineDevices.length === 0 || pendingRule !== null}
              onClick={() => {
                setEditor('new');
                setMessage(null);
              }}
            >
              New routine
            </button>
          )}
        </div>
        {!loading && routineDevices.length === 0 && (
          <p className="feedback">Add a device before creating a routine.</p>
        )}
        {editor !== null && (
          <RuleForm
            key={editor === 'new' ? 'new' : `edit-${editor.id}`}
            rule={editor === 'new' ? undefined : editor}
            devices={routineDevices}
            onSaved={handleSavedRule}
            onCancel={() => setEditor(null)}
          />
        )}
        {!loading && rules.length === 0 && <p className="empty-state">No routines yet.</p>}
        <ul className="dashboard__rules">
          {rules.map((rule) => (
            <li key={rule.id} id={`routine-${rule.id}`} tabIndex={-1}>
              <div className="routine-summary">
                <h3>{rule.name}</h3>
                <div className="routine-summary__meta">
                  <small>
                    {rule.triggerType === 'MANUAL'
                      ? 'Manual'
                      : rule.triggerType === 'SCHEDULE'
                        ? 'Scheduled'
                        : 'Device state'}{' '}
                    · {rule.actions.length} {rule.actions.length === 1 ? 'action' : 'actions'}
                  </small>
                  <span
                    className={rule.enabled ? 'status-badge status-badge--active' : 'status-badge'}
                  >
                    {rule.enabled ? 'Enabled' : 'Disabled'}
                  </span>
                </div>
                {rule.triggerType === 'SCHEDULE' && (
                  <>
                    {rule.trigger.solar && <small>{solarScheduleLabel(rule.trigger.solar)}</small>}
                    {rule.trigger.timer && <small>{timerLabel(rule.trigger.timer)}</small>}
                    <small>{nextRunLabel(rule)}</small>
                  </>
                )}
                {rule.triggerType === 'DEVICE_STATE' && (
                  <small>{stateTriggerLabel(rule, devices)}</small>
                )}
                {rule.condition && <small>{conditionLabel(rule.condition, devices)}</small>}
              </div>
              <div className="routine-buttons">
                <button
                  type="button"
                  aria-label={`${pins.rules.includes(rule.id) ? 'Unpin' : 'Pin'} routine ${rule.name}`}
                  onClick={() => togglePin('rules', rule.id)}
                >
                  {pins.rules.includes(rule.id) ? 'Unpin' : 'Pin'}
                </button>
                {rule.triggerType === 'MANUAL' && (
                  <>
                    <button
                      type="button"
                      className="button--primary"
                      aria-label={`Run ${rule.name}`}
                      disabled={!rule.enabled || pendingRule !== null}
                      onClick={() => void handleRunRule(rule)}
                    >
                      Run
                    </button>
                    <button
                      type="button"
                      aria-label={
                        previewId === rule.id
                          ? `Close preview for ${rule.name}`
                          : `Preview ${rule.name}`
                      }
                      aria-expanded={previewId === rule.id}
                      aria-controls={previewId === rule.id ? `preview-${rule.id}` : undefined}
                      onClick={() =>
                        setPreviewId((current) => (current === rule.id ? null : rule.id))
                      }
                    >
                      {previewId === rule.id ? 'Close preview' : 'Preview'}
                    </button>
                  </>
                )}
                {rule.trigger.timer && rule.enabled && (
                  <button
                    type="button"
                    aria-label={`Restart timer for ${rule.name}`}
                    disabled={pendingRule !== null}
                    onClick={() => void handleRestartTimer(rule)}
                  >
                    Restart timer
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
                <button
                  type="button"
                  aria-label={`Edit ${rule.name}`}
                  disabled={pendingRule !== null || editor !== null}
                  onClick={() => {
                    setEditor(rule);
                    setMessage(null);
                  }}
                >
                  Edit
                </button>
                <button
                  type="button"
                  className="button--danger"
                  aria-label={`Delete ${rule.name}`}
                  disabled={pendingRule !== null}
                  onClick={() => void handleDeleteRule(rule)}
                >
                  Delete
                </button>
              </div>
              {rule.triggerType === 'MANUAL' && previewId === rule.id && (
                <RoutinePreview rule={rule} devices={devices} stale={stale} />
              )}
              <RoutineHistory runs={rule.recentRuns} devices={devices} />
              {lastRun?.ruleId === rule.id && (
                <div className="routine-outcome">
                  <p role="status">
                    {lastRun.result.actions.length === 0
                      ? 'No actions ran.'
                      : `${lastRun.result.actions.filter((action) => action.succeeded).length} of ${lastRun.result.actions.length} actions succeeded.`}
                    {lastRun.result.truncated &&
                      ' Some actions were skipped because the run reached its limit.'}
                    {(lastRun.result.pendingActions ?? 0) > 0 &&
                      ` ${lastRun.result.pendingActions} more ${lastRun.result.pendingActions === 1 ? 'action is' : 'actions are'} waiting on their delay; the result will appear in the run history.`}
                  </p>
                  {lastRun.result.actions.length > 0 && (
                    <RuleActionResults
                      actions={lastRun.result.actions}
                      ruleId={rule.id}
                      devices={devices}
                    />
                  )}
                </div>
              )}
            </li>
          ))}
        </ul>
      </section>
    </main>
  );
}
