import { act, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';

import { api, ApiError } from '@/api/client';
import { subscribe } from '@/api/websocket';
import { Dashboard } from '@/components/Dashboard';
import type { Dashboard as DashboardPayload, RuleRun, SmartSpeaker, User } from '@/types';

vi.mock('@/api/websocket', () => ({ subscribe: vi.fn() }));

const mockAdmin: User = {
  id: 'user-1',
  name: 'Admin',
  email: 'admin@example.com',
  role: 'admin',
};

const initial: DashboardPayload = {
  householdId: 'home',
  devices: [
    {
      id: 'light-1',
      name: 'Kitchen',
      ipAddress: '127.0.0.1',
      type: 'light',
      status: 'ONLINE',
      powerOn: true,
      brightness: 80,
      color: '#ffffff',
    },
  ],
  rules: [
    {
      id: 'r1',
      name: 'Bedtime',
      enabled: true,
      triggerType: 'MANUAL',
      trigger: {},
      actions: [{ deviceId: 'light-1', command: 'turnOff', params: {} }],
    },
    { id: 'r2', name: 'Paused', enabled: false, triggerType: 'MANUAL', trigger: {}, actions: [] },
    {
      id: 'r3',
      name: 'Scheduled',
      enabled: true,
      triggerType: 'SCHEDULE',
      trigger: { cron: '0 22 * * *' },
      actions: [],
    },
  ],
};

beforeEach(() => {
  vi.mocked(subscribe).mockReturnValue(vi.fn());
  vi.spyOn(api, 'getDashboard').mockResolvedValue(initial);
});

describe('ESPHome speakers', () => {
  const speaker: SmartSpeaker = {
    id: 'echo-1',
    name: 'Echo Dot 2',
    ipAddress: 'echo.local',
    type: 'speaker',
    driver: 'esphome',
    status: 'ONLINE',
    connected: true,
    powerOn: false,
    volume: 25,
    muted: false,
    supportsStop: true,
    supportsMute: true,
    playbackState: 'STOPPED',
    currentTrack: '',
  };

  it('adds a speaker by host from the scan dialog and routes playback', async () => {
    vi.spyOn(api, 'discover').mockResolvedValue([]);
    const user = userEvent.setup();
    const register = vi.spyOn(api, 'registerDevice').mockResolvedValue({ registered: speaker.id });
    vi.spyOn(api, 'getDevice').mockResolvedValue(speaker);
    const send = vi.spyOn(api, 'sendCommand').mockResolvedValue({
      ...speaker,
      playbackState: 'PLAYING',
    });
    render(<Dashboard user={mockAdmin} />);
    await user.click(await screen.findByRole('button', { name: 'Scan for devices' }));
    await user.type(screen.getByLabelText('IP address or host'), 'echo.local');
    await user.click(screen.getByRole('button', { name: 'Add speaker' }));
    expect(register).toHaveBeenCalledWith({
      householdId: 'home',
      name: 'Echo Dot 2',
      ipAddress: 'echo.local',
      type: 'speaker',
      metadata: { driver: 'esphome' },
    });
    const play = await screen.findByRole('button', { name: 'Play test sound' });
    await user.click(play);
    expect(await screen.findByText('Playing · 25% volume')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Pause' })).toBeDisabled();
    expect(send.mock.calls).toEqual([[speaker.id, 'play', {}]]);
  });

  it('reflects live volume updates, a failed connection, and recovery', async () => {
    const offline: SmartSpeaker = { ...speaker, status: 'ERROR', connected: false };
    let emit!: Parameters<typeof subscribe>[0];
    vi.mocked(subscribe).mockImplementation((onEvent) => {
      emit = onEvent;
      return vi.fn();
    });
    vi.mocked(api.getDashboard).mockResolvedValue({ ...initial, devices: [speaker] });
    vi.spyOn(api, 'sendCommand').mockRejectedValue(new ApiError(409, 'Echo disconnected'));
    vi.spyOn(api, 'getDevice').mockResolvedValue(offline);
    render(<Dashboard user={mockAdmin} />);
    const play = await screen.findByRole('button', { name: 'Play test sound' });
    act(() => emit({ type: 'device_state', device: { ...speaker, volume: 32 } }));
    expect(screen.getByLabelText('Volume (%)')).toHaveValue(32);
    await userEvent.click(play);
    expect(await screen.findByRole('alert')).toHaveTextContent('Echo disconnected');
    expect(await screen.findByText('Speaker offline')).toBeInTheDocument();
    expect(play).toBeDisabled();
    act(() => emit({ type: 'device_state', device: { ...speaker, volume: 40 } }));
    expect(play).toBeEnabled();
    expect(screen.getByLabelText('Volume (%)')).toHaveValue(40);
  });

  it('keeps a live volume update when an older command response arrives', async () => {
    let emit!: Parameters<typeof subscribe>[0];
    vi.mocked(subscribe).mockImplementation((onEvent) => {
      emit = onEvent;
      return vi.fn();
    });
    vi.mocked(api.getDashboard).mockResolvedValue({ ...initial, devices: [speaker] });
    let respond!: (device: SmartSpeaker) => void;
    const send = vi.spyOn(api, 'sendCommand').mockReturnValue(
      new Promise((resolve) => {
        respond = resolve;
      }),
    );
    render(<Dashboard user={mockAdmin} />);
    const user = userEvent.setup();
    const volume = await screen.findByLabelText('Volume (%)');
    await user.clear(volume);
    await user.type(volume, '50');
    await user.click(screen.getByRole('button', { name: 'Set volume' }));
    expect(send).toHaveBeenCalledWith(speaker.id, 'setVolume', { level: 50 });

    act(() => emit({ type: 'device_state', device: { ...speaker, volume: 55 } }));
    respond({ ...speaker, volume: 50 });
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'Play test sound' })).toBeEnabled(),
    );
    expect(volume).toHaveValue(55);
  });
});

describe('dashboard routines', () => {
  it('deletes a routine only after confirmation', async () => {
    const confirm = vi.spyOn(window, 'confirm').mockReturnValue(false);
    const remove = vi.spyOn(api, 'deleteRule').mockResolvedValue();
    render(<Dashboard user={mockAdmin} />);
    const button = await screen.findByRole('button', { name: 'Delete Bedtime' });
    await userEvent.click(button);
    expect(remove).not.toHaveBeenCalled();
    confirm.mockReturnValue(true);
    await userEvent.click(button);
    expect(remove).toHaveBeenCalledWith('r1');
    await waitFor(() => expect(screen.queryByText('Bedtime')).not.toBeInTheDocument());
    confirm.mockRestore();
  });

  it('creates a routine and immediately shows the saved result', async () => {
    vi.spyOn(api, 'createRule').mockImplementation((rule) =>
      Promise.resolve({ ...rule, enabled: true }),
    );
    render(<Dashboard user={mockAdmin} />);
    await screen.findByText('Bedtime');
    await userEvent.click(screen.getByRole('button', { name: 'New routine' }));
    await userEvent.type(screen.getByLabelText('Routine name'), 'Leaving home');
    await userEvent.selectOptions(screen.getByLabelText('Device'), 'light-1');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(await screen.findByText('Leaving home')).toBeInTheDocument();
    expect(screen.queryByRole('form')).not.toBeInTheDocument();
    expect(screen.getByRole('status')).toHaveTextContent('Routine saved');
  });

  it('edits a saved routine using its existing actions', async () => {
    const saved = { ...initial.rules[0]!, name: 'Evening' };
    const update = vi.spyOn(api, 'updateRule').mockResolvedValue(saved);
    render(<Dashboard user={mockAdmin} />);
    await userEvent.click(await screen.findByRole('button', { name: 'Edit Bedtime' }));
    const name = screen.getByLabelText('Routine name');
    expect(name).toHaveValue('Bedtime');
    expect(screen.getByLabelText('Command')).toHaveValue('turnOff');
    await userEvent.clear(name);
    await userEvent.type(name, 'Evening');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(await screen.findByText('Evening')).toBeInTheDocument();
    expect(update).toHaveBeenCalledWith('r1', {
      name: 'Evening',
      triggerType: 'MANUAL',
      trigger: {},
      actions: saved.actions,
    });
  });

  it('loads recent activity for the selected device', async () => {
    const activity = vi.spyOn(api, 'getDeviceActivity').mockResolvedValue([
      {
        id: '1',
        occurredAt: 1730000000,
        actorType: 'RULE',
        actorName: 'Bedtime',
        command: 'turnOff',
        succeeded: true,
      },
    ]);
    render(<Dashboard user={mockAdmin} />);
    await userEvent.click(await screen.findByRole('button', { name: 'Activity for Kitchen' }));
    expect(await screen.findByText('Turn off · Succeeded · Routine “Bedtime”')).toBeInTheDocument();
    expect(activity).toHaveBeenCalledWith('light-1');
  });

  it('runs an enabled manual routine and refreshes the device state', async () => {
    vi.spyOn(api, 'triggerRule').mockResolvedValue({
      fired: ['r1'],
      actions: [
        {
          ruleId: 'r1',
          ruleName: 'Bedtime',
          deviceId: 'light-1',
          command: 'turnOff',
          succeeded: true,
        },
        {
          ruleId: 'r1',
          ruleName: 'Bedtime',
          deviceId: 'echo',
          command: 'play',
          succeeded: false,
          error: 'Speaker offline',
        },
      ],
      truncated: false,
    });
    vi.mocked(api.getDashboard)
      .mockResolvedValueOnce(initial)
      .mockResolvedValue({
        ...initial,
        devices: initial.devices.map((device) => ({ ...device, powerOn: false })),
      });
    render(<Dashboard user={mockAdmin} />);
    await userEvent.click(await screen.findByRole('button', { name: 'Run Bedtime' }));
    expect(api.triggerRule).toHaveBeenCalledWith('r1');
    expect(await screen.findByRole('button', { name: 'Turn on' })).toBeInTheDocument();
    expect(screen.getByRole('status')).toHaveTextContent('1 of 2 actions succeeded');
    expect(screen.getByText(/Speaker offline/)).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Run Paused' })).toBeDisabled();
    expect(screen.queryByRole('button', { name: 'Run Scheduled' })).not.toBeInTheDocument();
  });

  it('prevents overlapping runs while a trigger is pending', async () => {
    let resolve!: (value: RuleRun) => void;
    const response = new Promise<RuleRun>((done) => {
      resolve = done;
    });
    vi.spyOn(api, 'triggerRule').mockReturnValue(response);
    render(<Dashboard user={mockAdmin} />);
    await userEvent.click(await screen.findByRole('button', { name: 'Run Bedtime' }));
    expect(screen.getByRole('button', { name: 'Run Bedtime' })).toBeDisabled();
    await userEvent.click(screen.getByRole('button', { name: 'Run Bedtime' }));
    expect(api.triggerRule).toHaveBeenCalledOnce();
    await act(async () => {
      resolve({ fired: ['r1'], actions: [], truncated: false });
      await response;
    });
    expect(screen.getByRole('button', { name: 'Run Bedtime' })).toBeEnabled();
  });

  it('shows a trigger error without claiming that a routine ran', async () => {
    vi.spyOn(api, 'triggerRule').mockRejectedValue(new ApiError(404, 'rule is disabled'));
    render(<Dashboard user={mockAdmin} />);
    await userEvent.click(await screen.findByRole('button', { name: 'Run Bedtime' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('rule is disabled');
    expect(screen.queryByRole('status')).not.toBeInTheDocument();
  });

  it('distinguishes a refresh failure from a trigger failure', async () => {
    vi.spyOn(api, 'triggerRule').mockResolvedValue({
      fired: ['r1'],
      actions: [],
      truncated: false,
    });
    vi.mocked(api.getDashboard)
      .mockResolvedValueOnce(initial)
      .mockRejectedValue(new Error('offline'));
    render(<Dashboard user={mockAdmin} />);
    await userEvent.click(await screen.findByRole('button', { name: 'Run Bedtime' }));
    expect(await screen.findByRole('alert')).toHaveTextContent(
      'Routine triggered, but device states could not be refreshed',
    );
  });

  it('explains why a routine cannot be created without devices', async () => {
    vi.mocked(api.getDashboard).mockResolvedValue({ ...initial, devices: [], rules: [] });
    render(<Dashboard user={mockAdmin} />);
    expect(await screen.findByText('Add a device before creating a routine.')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'New routine' })).toBeDisabled();
    expect(within(screen.getByRole('main')).getByText('No routines yet.')).toBeInTheDocument();
  });
});

describe('connection status', () => {
  type Handler = Parameters<typeof subscribe>[0];
  let emit!: Handler;
  let loseConnection!: () => void;

  beforeEach(() => {
    vi.mocked(subscribe).mockImplementation((onEvent, options) => {
      emit = onEvent;
      loseConnection = () => options?.onReconnecting?.();
      return vi.fn();
    });
  });

  it('shows no indicator or outdated marks while connected', async () => {
    render(<Dashboard user={mockAdmin} />);
    await screen.findByRole('article', { name: 'Kitchen' });
    expect(screen.queryByText(/Reconnecting/)).not.toBeInTheDocument();
    expect(screen.getByRole('article', { name: 'Kitchen' })).not.toHaveAttribute('data-stale');
  });

  it('shows a reconnecting indicator and marks device states as outdated', async () => {
    render(<Dashboard user={mockAdmin} />);
    await screen.findByRole('article', { name: 'Kitchen' });
    act(() => loseConnection());
    expect(screen.getByRole('status')).toHaveTextContent('Reconnecting');
    const card = screen.getByRole('article', { name: 'Kitchen' });
    expect(card).toHaveAttribute('data-stale', 'true');
    expect(within(card).getByText('May be outdated')).toBeInTheDocument();
  });

  it('refreshes to the current state and clears the indicator on the next snapshot', async () => {
    render(<Dashboard user={mockAdmin} />);
    await screen.findByRole('button', { name: 'Turn off' });
    act(() => loseConnection());
    act(() =>
      emit({
        type: 'snapshot',
        payload: {
          ...initial,
          devices: initial.devices.map((device) => ({ ...device, powerOn: false })),
        },
      }),
    );
    expect(screen.getByRole('button', { name: 'Turn on' })).toBeInTheDocument();
    expect(screen.queryByText(/Reconnecting/)).not.toBeInTheDocument();
    expect(screen.getByRole('article', { name: 'Kitchen' })).not.toHaveAttribute('data-stale');
  });

  it('stays outdated until a snapshot arrives', async () => {
    render(<Dashboard user={mockAdmin} />);
    await screen.findByRole('article', { name: 'Kitchen' });
    act(() => loseConnection());
    act(() => emit({ type: 'device_state', device: { ...initial.devices[0]!, powerOn: false } }));
    expect(screen.getByText(/Reconnecting/)).toBeInTheDocument();
  });
});

describe('automatic routine summaries', () => {
  it('shows the next scheduled run in the configured timezone', async () => {
    vi.mocked(api.getDashboard).mockResolvedValue({
      ...initial,
      rules: [
        {
          ...initial.rules[2]!,
          trigger: { cron: '0 22 * * *', timezone: 'America/Los_Angeles' },
          nextRunAt: '2026-11-04T06:00:00Z',
        },
      ],
    });
    render(<Dashboard user={mockAdmin} />);
    expect(await screen.findByText(/Next run:/)).toHaveTextContent('America/Los_Angeles');
    expect(screen.queryByRole('button', { name: 'Run Scheduled' })).not.toBeInTheDocument();
  });
});

describe('dashboard device management', () => {
  it('shows Rename and Remove to admins only', async () => {
    const { unmount } = render(<Dashboard user={mockAdmin} />);
    expect(await screen.findByRole('button', { name: 'Remove Kitchen' })).toBeInTheDocument();
    unmount();

    render(<Dashboard user={{ ...mockAdmin, role: 'user' }} />);
    await screen.findByRole('heading', { name: 'Kitchen' });
    expect(screen.queryByRole('button', { name: 'Remove Kitchen' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Rename Kitchen' })).not.toBeInTheDocument();
  });

  it('removes the card once the hub confirms', async () => {
    const user = userEvent.setup();
    vi.spyOn(window, 'confirm').mockReturnValue(true);
    vi.spyOn(api, 'unregisterDevice').mockResolvedValue(undefined);
    render(<Dashboard user={mockAdmin} />);

    await user.click(await screen.findByRole('button', { name: 'Remove Kitchen' }));

    expect(api.unregisterDevice).toHaveBeenCalledWith('light-1');
    expect(await screen.findByText('No devices registered yet.')).toBeInTheDocument();
  });

  it('shows the renamed device from the hub response', async () => {
    const user = userEvent.setup();
    const [light] = initial.devices;
    if (light === undefined) {
      throw new Error('fixture needs a device');
    }
    vi.spyOn(api, 'renameDevice').mockResolvedValue({ ...light, name: 'Sofa lamp' });
    render(<Dashboard user={mockAdmin} />);

    await user.click(await screen.findByRole('button', { name: 'Rename Kitchen' }));
    await user.clear(screen.getByLabelText('Name'));
    await user.type(screen.getByLabelText('Name'), 'Sofa lamp{Enter}');

    expect(api.renameDevice).toHaveBeenCalledWith('light-1', 'Sofa lamp');
    expect(await screen.findByRole('heading', { name: 'Sofa lamp' })).toBeInTheDocument();
  });

  it('reports a failed removal and keeps the card', async () => {
    const user = userEvent.setup();
    vi.spyOn(window, 'confirm').mockReturnValue(true);
    vi.spyOn(api, 'unregisterDevice').mockRejectedValue(
      new ApiError(403, 'administrator permission required'),
    );
    render(<Dashboard user={mockAdmin} />);

    await user.click(await screen.findByRole('button', { name: 'Remove Kitchen' }));

    expect(await screen.findByText('administrator permission required')).toBeInTheDocument();
    expect(screen.getByRole('heading', { name: 'Kitchen' })).toBeInTheDocument();
  });
});
