import { render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi, beforeEach } from 'vitest';

import { api } from '@/api/client';
import { DeviceDiscovery } from '@/components/DeviceDiscovery';
import type { DeviceRegistration, DiscoveredDevice, Light } from '@/types';

vi.mock('@/api/client');

const mockLight: DeviceRegistration = {
  id: 'mock-light-001',
  householdId: '',
  name: 'Living Room Light',
  ipAddress: '192.168.1.100',
  type: 'light',
  status: 'ONLINE',
  attributes: { brightness: 100, color: '#FFFFFF' },
};

const mockSpeaker: DeviceRegistration = {
  id: 'mock-speaker-001',
  householdId: '',
  name: 'Kitchen Speaker',
  ipAddress: '192.168.1.101',
  type: 'speaker',
  status: 'ONLINE',
  attributes: { connected: false, volume: 50, playbackState: 'STOPPED' },
};

const registeredLight: Light = {
  id: 'mock-light-001',
  name: 'Living Room Light',
  ipAddress: '192.168.1.100',
  type: 'light',
  status: 'ONLINE',
  powerOn: false,
  brightness: 100,
  color: '#FFFFFF',
};

describe('DeviceDiscovery', () => {
  beforeEach(() => {
    vi.clearAllMocks();
  });

  it('scans for devices on mount', async () => {
    vi.spyOn(api, 'discover').mockResolvedValue([mockLight, mockSpeaker]);

    render(
      <DeviceDiscovery
        householdId="home-1"
        registeredDeviceIds={new Set()}
        onDeviceRegistered={() => {}}
        onBridgePaired={() => {}}
        onClose={() => {}}
      />,
    );

    await waitFor(() => {
      expect(screen.getByText('Living Room Light')).toBeInTheDocument();
    });
  });

  it('filters out already registered devices', async () => {
    const registered = new Set([mockLight.id]);
    vi.spyOn(api, 'discover').mockResolvedValue([mockLight, mockSpeaker]);

    render(
      <DeviceDiscovery
        householdId="home-1"
        registeredDeviceIds={registered}
        onDeviceRegistered={() => {}}
        onBridgePaired={() => {}}
        onClose={() => {}}
      />,
    );

    await waitFor(() => {
      expect(screen.queryByText('Living Room Light')).not.toBeInTheDocument();
      expect(screen.getByText('Kitchen Speaker')).toBeInTheDocument();
    });
  });

  it('allows user to customize device name before registration', async () => {
    const user = userEvent.setup();
    vi.spyOn(api, 'discover').mockResolvedValue([mockLight]);
    vi.mocked(api.registerDevice).mockResolvedValue({ registered: mockLight.id });
    vi.mocked(api.getDevice).mockResolvedValue(registeredLight);

    const onRegistered = vi.fn();

    render(
      <DeviceDiscovery
        householdId="home-1"
        registeredDeviceIds={new Set()}
        onDeviceRegistered={onRegistered}
        onBridgePaired={() => {}}
        onClose={() => {}}
      />,
    );

    await waitFor(() => {
      expect(screen.getByText('Living Room Light')).toBeInTheDocument();
    });

    const nameInput = screen.getByDisplayValue<HTMLInputElement>('Living Room Light');
    await user.clear(nameInput);
    await user.type(nameInput, 'Kitchen Ceiling');

    await user.click(screen.getByRole('button', { name: 'Add' }));

    await waitFor(() => {
      expect(api.registerDevice).toHaveBeenCalledWith(
        expect.objectContaining({
          name: 'Kitchen Ceiling',
          id: mockLight.id,
          householdId: 'home-1',
        }),
      );
    });
  });

  it('calls onDeviceRegistered with the registered device', async () => {
    const user = userEvent.setup();
    vi.spyOn(api, 'discover').mockResolvedValue([mockLight]);
    vi.mocked(api.registerDevice).mockResolvedValue({ registered: mockLight.id });
    vi.mocked(api.getDevice).mockResolvedValue(registeredLight);

    const onRegistered = vi.fn();

    render(
      <DeviceDiscovery
        householdId="home-1"
        registeredDeviceIds={new Set()}
        onDeviceRegistered={onRegistered}
        onBridgePaired={() => {}}
        onClose={() => {}}
      />,
    );

    await waitFor(() => {
      expect(screen.getByText('Living Room Light')).toBeInTheDocument();
    });

    await user.click(screen.getByRole('button', { name: 'Add' }));

    await waitFor(() => {
      expect(onRegistered).toHaveBeenCalledWith(registeredLight);
    });
  });

  it('removes a device from the list after successful registration', async () => {
    const user = userEvent.setup();
    vi.spyOn(api, 'discover').mockResolvedValue([mockLight, mockSpeaker]);
    vi.mocked(api.registerDevice).mockResolvedValue({ registered: mockLight.id });
    vi.mocked(api.getDevice).mockResolvedValue(registeredLight);

    render(
      <DeviceDiscovery
        householdId="home-1"
        registeredDeviceIds={new Set()}
        onDeviceRegistered={() => {}}
        onBridgePaired={() => {}}
        onClose={() => {}}
      />,
    );

    await waitFor(() => {
      expect(screen.getByText('Living Room Light')).toBeInTheDocument();
      expect(screen.getByText('Kitchen Speaker')).toBeInTheDocument();
    });

    const addButtons = screen.getAllByRole('button', { name: 'Add' });
    await user.click(addButtons[0]!);

    await waitFor(() => {
      expect(screen.queryByText('Living Room Light')).not.toBeInTheDocument();
      expect(screen.getByText('Kitchen Speaker')).toBeInTheDocument();
    });
  });

  it('shows error when scan fails', async () => {
    vi.spyOn(api, 'discover').mockRejectedValue(new Error('Network error'));

    render(
      <DeviceDiscovery
        householdId="home-1"
        registeredDeviceIds={new Set()}
        onDeviceRegistered={() => {}}
        onBridgePaired={() => {}}
        onClose={() => {}}
      />,
    );

    await waitFor(() => {
      expect(screen.getByRole('alert')).toHaveTextContent('Could not scan for devices');
    });
  });

  it('closes dialog when close button is clicked', async () => {
    const user = userEvent.setup();
    vi.spyOn(api, 'discover').mockResolvedValue([]);

    const onClose = vi.fn();

    render(
      <DeviceDiscovery
        householdId="home-1"
        registeredDeviceIds={new Set()}
        onDeviceRegistered={() => {}}
        onBridgePaired={() => {}}
        onClose={onClose}
      />,
    );

    await user.click(screen.getByRole('button', { name: 'Done' }));

    expect(onClose).toHaveBeenCalled();
  });

  it('waits for the operator to press the Hue link button and supports retry', async () => {
    const user = userEvent.setup();
    const candidate: DiscoveredDevice = {
      id: 'bridge',
      name: 'Philips Hue Bridge',
      ipAddress: '192.168.1.20',
      type: 'generic',
      metadata: { driver: 'hue-bridge' },
    };
    const dashboard = {
      householdId: 'home-1',
      devices: [registeredLight],
      rules: [],
      rooms: [],
      lightTimers: [],
    };
    const onBridgePaired = vi.fn();
    vi.spyOn(api, 'discover').mockResolvedValue([candidate]);
    const pair = vi
      .spyOn(api, 'pairHueBridge')
      .mockRejectedValueOnce(new Error('Link button required'))
      .mockResolvedValueOnce(dashboard);
    render(
      <DeviceDiscovery
        householdId="home-1"
        registeredDeviceIds={new Set()}
        onDeviceRegistered={() => {}}
        onBridgePaired={onBridgePaired}
        onClose={() => {}}
      />,
    );
    await user.click(await screen.findByRole('button', { name: 'Add' }));
    expect(screen.getByText(/Press the link button/)).toBeInTheDocument();
    expect(pair).not.toHaveBeenCalled();
    await user.click(screen.getByRole('button', { name: 'Authorize' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('Could not add Philips Hue Bridge');
    await user.click(screen.getByRole('button', { name: 'Authorize' }));
    expect(onBridgePaired).toHaveBeenCalledWith(dashboard);
    expect(pair).toHaveBeenCalledWith('bridge');
  });

  it('sends the discovered driver metadata back when registering', async () => {
    const user = userEvent.setup();
    const hueLight: DiscoveredDevice = {
      id: '1b4e28ba-2fa1-81d2-883f-0016d3cca427',
      name: 'Sofa lamp',
      ipAddress: '10.44.44.5',
      type: 'light',
      status: 'ONLINE',
      attributes: { brightness: 100, color: '#FFFFFF' },
      metadata: { driver: 'hue', lightId: '1', color: true },
    };
    vi.spyOn(api, 'discover').mockResolvedValue([hueLight]);
    vi.mocked(api.registerDevice).mockResolvedValue({ registered: hueLight.id });
    vi.mocked(api.getDevice).mockResolvedValue({ ...registeredLight, id: hueLight.id });

    render(
      <DeviceDiscovery
        householdId="home-1"
        registeredDeviceIds={new Set()}
        onDeviceRegistered={() => {}}
        onBridgePaired={() => {}}
        onClose={() => {}}
      />,
    );
    await user.click(await screen.findByRole('button', { name: 'Add' }));

    await waitFor(() => {
      expect(api.registerDevice).toHaveBeenCalledWith(
        expect.objectContaining({
          id: hueLight.id,
          householdId: 'home-1',
          metadata: { driver: 'hue', lightId: '1', color: true },
        }),
      );
    });
  });
});
