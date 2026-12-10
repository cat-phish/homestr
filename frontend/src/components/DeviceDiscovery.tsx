import { useCallback, useEffect, useState } from 'react';
import { api, ApiError } from '@/api/client';
import { SpeakerRegistration } from '@/components/SpeakerRegistration';
import type { Dashboard, Device, DiscoveredDevice } from '@/types';

interface Props {
  householdId: string;
  registeredDeviceIds: Set<string>;
  onDeviceRegistered: (device: Device) => void;
  onBridgePaired: (dashboard: Dashboard) => void;
  onClose: () => void;
}

export function DeviceDiscovery({
  householdId,
  registeredDeviceIds,
  onDeviceRegistered,
  onBridgePaired,
  onClose,
}: Props) {
  const [discovered, setDiscovered] = useState<DiscoveredDevice[]>([]);
  const [scanning, setScanning] = useState(true);
  const [registering, setRegistering] = useState<string | null>(null);
  const [pairing, setPairing] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [customNames, setCustomNames] = useState<Record<string, string>>({});

  const handleScan = useCallback(async (): Promise<void> => {
    setScanning(true);
    setError(null);
    setPairing(null);
    setDiscovered([]);
    try {
      setDiscovered(await api.discover());
    } catch (cause) {
      setError(cause instanceof ApiError ? cause.message : 'Could not scan for devices.');
    } finally {
      setScanning(false);
    }
  }, []);

  useEffect(() => {
    void handleScan();
  }, [handleScan]);

  const handleRegister = async (device: DiscoveredDevice): Promise<void> => {
    const bridge = device.metadata?.driver === 'hue-bridge';
    if (bridge && pairing !== device.id) {
      setPairing(device.id);
      setError(null);
      return;
    }
    setRegistering(device.id);
    setError(null);
    try {
      if (bridge) {
        onBridgePaired(await api.pairHueBridge(device.id));
        setPairing(null);
      } else {
        const name = (customNames[device.id] ?? device.name).trim();
        if (!name) {
          setError('Please enter a device name.');
          return;
        }
        const result = await api.registerDevice({ ...device, householdId, name });
        onDeviceRegistered(await api.getDevice(result.registered));
      }
      setDiscovered((current) => current.filter((entry) => entry.id !== device.id));
    } catch (cause) {
      setError(cause instanceof ApiError ? cause.message : `Could not add ${device.name}.`);
    } finally {
      setRegistering(null);
    }
  };

  const availableDevices = discovered.filter((device) => !registeredDeviceIds.has(device.id));
  return (
    <dialog open className="device-discovery">
      <div className="device-discovery__header">
        <h2>Scan for devices</h2>
        <button type="button" aria-label="Close" onClick={onClose} disabled={registering !== null}>
          ×
        </button>
      </div>

      {scanning && <p role="status">Scanning for devices…</p>}
      {error && <p role="alert">{error}</p>}
      {!scanning && !error && availableDevices.length === 0 && <p>No new devices found.</p>}

      {availableDevices.length > 0 && (
        <ul className="device-discovery__list">
          {availableDevices.map((device) => {
            const bridge = device.metadata?.driver === 'hue-bridge';
            const awaitingButton = pairing === device.id;
            const available = device.metadata?.canRegister !== false;
            return (
              <li key={device.id} className="device-discovery__item">
                <div className="device-discovery__info">
                  {bridge || !available ? (
                    <strong>{device.name}</strong>
                  ) : (
                    <label>
                      <small className="device-discovery__label">{device.name}</small>
                      <input
                        type="text"
                        placeholder="Device name"
                        defaultValue={device.name}
                        maxLength={100}
                        onChange={(event) =>
                          setCustomNames((current) => ({
                            ...current,
                            [device.id]: event.target.value,
                          }))
                        }
                        disabled={registering === device.id}
                      />
                    </label>
                  )}
                  <small>{device.ipAddress}</small>
                  {!available && <small>No Echo adapter is configured for this address.</small>}
                  {awaitingButton && (
                    <p>Press the link button on this Hue bridge, then authorize it.</p>
                  )}
                </div>
                <button
                  type="button"
                  disabled={!available || registering !== null || scanning}
                  onClick={() => void handleRegister(device)}
                >
                  {registering === device.id ? 'Adding…' : awaitingButton ? 'Authorize' : 'Add'}
                </button>
              </li>
            );
          })}
        </ul>
      )}

      <h3>Add an Echo by address</h3>
      <SpeakerRegistration householdId={householdId} onDeviceRegistered={onDeviceRegistered} />

      <div className="device-discovery__footer">
        <button
          type="button"
          onClick={() => void handleScan()}
          disabled={scanning || registering !== null}
        >
          Scan again
        </button>
        <button type="button" onClick={onClose} disabled={registering !== null}>
          Done
        </button>
      </div>
    </dialog>
  );
}
