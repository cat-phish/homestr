import { act, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';

import { api, ApiError } from '@/api/client';
import { subscribe } from '@/api/websocket';
import { Dashboard } from '@/components/Dashboard';
import type {
  AutomationRule,
  Dashboard as DashboardPayload,
  RuleRun,
  SmartSpeaker,
  User,
} from '@/types';

vi.mock('@/api/websocket', () => ({ subscribe: vi.fn() }));

const mockAdmin: User = {
  id: 'user-1',
  name: 'Admin',
  email: 'admin@example.com',
  role: 'admin',
};

const initial: DashboardPayload = {
  householdId: 'home',
  rooms: [],
  lightTimers: [],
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
  localStorage.clear();
  vi.mocked(subscribe).mockReturnValue(vi.fn());
  vi.spyOn(api, 'getDashboard').mockResolvedValue(initial);
});

it('updates rooms and assignments through administrator controls', async () => {
  const room = { id: 'room-1', name: 'Galley', floor: 'Downstairs', deviceIds: [] };
  const assigned = { ...room, deviceIds: ['light-1'] };
  const renamed = { ...assigned, name: 'Kitchen and dining' };
  const create = vi.spyOn(api, 'createRoom').mockResolvedValue({ rooms: [room] });
  const assign = vi.spyOn(api, 'assignDeviceRoom').mockResolvedValue({ rooms: [assigned] });
  const update = vi.spyOn(api, 'updateRoom').mockResolvedValue({ rooms: [renamed] });
  const remove = vi.spyOn(api, 'deleteRoom').mockResolvedValue({ rooms: [] });
  vi.spyOn(window, 'confirm').mockReturnValue(true);
  const user = userEvent.setup();
  render(<Dashboard user={mockAdmin} />);
  expect(await screen.findByRole('heading', { name: 'Unassigned' })).toBeVisible();
  await user.click(screen.getByRole('button', { name: 'New room' }));
  await user.type(screen.getByRole('textbox', { name: 'Room name' }), room.name);
  await user.type(screen.getByRole('textbox', { name: 'Floor label (optional)' }), room.floor);
  await user.click(screen.getByRole('button', { name: 'Save room' }));
  expect(create).toHaveBeenCalledWith(room.name, room.floor);
  await user.selectOptions(screen.getByRole('combobox', { name: 'Room for Kitchen' }), room.id);
  expect(assign).toHaveBeenCalledWith('light-1', room.id);
  const group = await screen.findByRole('region', { name: room.name });
  expect(within(group).getByRole('heading', { name: 'Kitchen' })).toBeVisible();
  expect(screen.getByRole('heading', { name: room.floor })).toBeVisible();

  await user.click(within(group).getByRole('button', { name: 'Edit room' }));
  const name = screen.getByRole('textbox', { name: 'Room name' });
  await user.clear(name);
  await user.type(name, renamed.name);
  await user.click(screen.getByRole('button', { name: 'Save room' }));
  expect(update).toHaveBeenCalledWith(room.id, renamed.name, room.floor);
  await user.click(
    within(await screen.findByRole('region', { name: renamed.name })).getByRole('button', {
      name: 'Delete room',
    }),
  );
  expect(remove).toHaveBeenCalledWith(room.id);
  expect(await screen.findByRole('heading', { name: 'Unassigned' })).toBeVisible();
  expect(screen.getByRole('heading', { name: 'Kitchen' })).toBeVisible();
});

it('keeps pins and moves devices on live room snapshots for a member', async () => {
  let emit!: Parameters<typeof subscribe>[0];
  vi.mocked(subscribe).mockImplementation((onEvent) => {
    emit = onEvent;
    return vi.fn();
  });
  const user = userEvent.setup();
  render(<Dashboard user={{ ...mockAdmin, role: 'user' }} />);
  await user.click(await screen.findByRole('button', { name: 'Pin device Kitchen' }));
  act(() =>
    emit({
      type: 'snapshot',
      payload: {
        ...initial,
        rooms: [{ id: 'room-1', name: 'Galley', floor: null, deviceIds: ['light-1'] }],
      },
    }),
  );
  const room = screen.getByRole('region', { name: 'Galley' });
  expect(within(room).getByRole('heading', { name: 'Kitchen' })).toBeVisible();
  expect(screen.getByRole('link', { name: 'Kitchen' })).toHaveAttribute('href', '#device-light-1');
  expect(screen.getByRole('heading', { name: 'No floor' })).toBeVisible();
  expect(screen.queryByRole('button', { name: /new room|edit room|delete room/i })).toBeNull();
  expect(screen.queryByRole('combobox', { name: 'Room for Kitchen' })).toBeNull();
});

it('lets a member turn off room and floor lights and shows which light failed', async () => {
  let emit!: Parameters<typeof subscribe>[0];
  vi.mocked(subscribe).mockImplementation((onEvent) => {
    emit = onEvent;
    return vi.fn();
  });
  vi.mocked(api.getDashboard).mockResolvedValue({
    ...initial,
    rooms: [
      { id: 'galley', name: 'Galley', floor: 'Downstairs', deviceIds: ['light-1'] },
      { id: 'dining', name: 'Dining room', floor: 'Downstairs', deviceIds: [] },
    ],
  });
  const turnOff = vi
    .spyOn(api, 'turnOffLightGroup')
    .mockResolvedValueOnce({ results: [] })
    .mockResolvedValueOnce({
      results: [
        { deviceId: 'light-1', name: 'Kitchen', ok: true },
        { deviceId: 'light-2', name: 'Hall light', ok: false, error: 'device unreachable' },
      ],
    });
  const user = userEvent.setup();
  render(<Dashboard user={{ ...mockAdmin, role: 'user' }} />);

  await user.click(await screen.findByRole('button', { name: 'All lights off in Dining room' }));
  expect(turnOff).toHaveBeenLastCalledWith({ roomId: 'dining' });
  expect(await screen.findByText('No lights in this group.')).toBeVisible();
  await user.click(screen.getByRole('button', { name: 'All lights off on floor Downstairs' }));
  expect(turnOff).toHaveBeenLastCalledWith({ floor: 'Downstairs' });
  expect(await screen.findByText('Hall light: device unreachable')).toBeVisible();

  const light = initial.devices[0];
  if (!light) throw new Error('Missing kitchen light fixture');
  act(() => emit({ type: 'device_state', device: { ...light, powerOn: false } }));
  expect(screen.getByRole('button', { name: 'Turn on' })).toBeVisible();
});

it('creates and cancels a light timer, then syncs the outcome on reconnect', async () => {
  let emit!: Parameters<typeof subscribe>[0];
  let reconnect!: () => void;
  vi.mocked(subscribe).mockImplementation((onEvent, options) => {
    emit = onEvent;
    reconnect = options!.onReconnecting!;
    return vi.fn();
  });
  const timer = {
    id: 'timer-1',
    deviceId: 'light-1',
    creatorId: 'user-1',
    deadline: Math.floor(Date.now() / 1000) + 90,
    status: 'PENDING',
  } as const;
  const create = vi.spyOn(api, 'createLightTimer').mockResolvedValue(timer);
  const cancel = vi.spyOn(api, 'cancelLightTimer').mockResolvedValue({
    ...timer,
    status: 'CANCELLED',
  });
  const user = userEvent.setup();
  render(<Dashboard user={{ ...mockAdmin, role: 'user' }} />);
  await user.click(await screen.findByRole('button', { name: 'Turn off in…' }));
  const minutes = screen.getByRole('spinbutton', { name: 'Minutes' });
  await user.clear(minutes);
  await user.type(minutes, '2');
  await user.click(screen.getByRole('button', { name: 'Start timer' }));
  expect(create).toHaveBeenCalledWith('light-1', 120);
  expect(await screen.findByText(/Turns off in 1:/)).toBeVisible();
  await user.click(screen.getByRole('button', { name: 'Cancel timer' }));
  expect(cancel).toHaveBeenCalledWith('light-1', 'timer-1');
  expect(await screen.findByText('Timer cancelled.')).toBeVisible();

  act(() => reconnect());
  act(() =>
    emit({
      type: 'snapshot',
      payload: { ...initial, lightTimers: [{ ...timer, status: 'MISSED' }] },
    }),
  );
  expect(screen.getByText('Timer missed while the hub was offline.')).toBeVisible();
});

it('keeps pins across reloads and reconciles them for the signed-in account', async () => {
  let emit!: Parameters<typeof subscribe>[0];
  vi.mocked(subscribe).mockImplementation((onEvent) => {
    emit = onEvent;
    return vi.fn();
  });
  const view = render(<Dashboard user={mockAdmin} />);
  await userEvent.click(await screen.findByRole('button', { name: 'Pin device Kitchen' }));
  await userEvent.click(screen.getByRole('button', { name: 'Pin routine Bedtime' }));
  view.unmount();

  const reloaded = render(<Dashboard user={mockAdmin} />);
  const pinned = within(await screen.findByRole('region', { name: 'Pinned' }));
  const shortcut = pinned.getByRole('link', { name: 'Kitchen' });
  expect(document.getElementById(shortcut.getAttribute('href')!.slice(1))).toHaveAccessibleName(
    'Kitchen',
  );
  expect(pinned.getByRole('link', { name: 'Bedtime' })).toBeVisible();

  reloaded.rerender(<Dashboard user={{ ...mockAdmin, id: 'other' }} />);
  await screen.findByRole('button', { name: 'Pin device Kitchen' });
  expect(screen.queryByRole('region', { name: 'Pinned' })).toBeNull();

  reloaded.rerender(<Dashboard user={mockAdmin} />);
  await screen.findByRole('region', { name: 'Pinned' });
  act(() =>
    emit({
      type: 'snapshot',
      payload: {
        ...initial,
        devices: initial.devices.map((device) => ({ ...device, name: 'Porch' })),
        rules: [],
      },
    }),
  );
  expect(screen.getByRole('link', { name: 'Porch' })).toBeVisible();
  expect(screen.queryByRole('link', { name: 'Bedtime' })).toBeNull();
  expect(localStorage.getItem('homestr:pins:user-1')).toBe(
    JSON.stringify({ devices: ['light-1'], rules: [] }),
  );
  await userEvent.click(screen.getByRole('button', { name: 'Unpin device Porch' }));
  expect(screen.queryByRole('region', { name: 'Pinned' })).toBeNull();
});

it.each(['{', 'null', '{"devices":"light-1","rules":[null]}'])(
  'loads the dashboard with invalid pin preferences %s',
  async (stored) => {
    localStorage.setItem('homestr:pins:user-1', stored);
    render(<Dashboard user={mockAdmin} />);
    expect(await screen.findByRole('button', { name: 'Pin device Kitchen' })).toBeVisible();
    expect(screen.queryByRole('region', { name: 'Pinned' })).toBeNull();
  },
);

it('shows live automatic run history and expands failures, skips, and interrupted runs', async () => {
  let emit!: Parameters<typeof subscribe>[0];
  vi.mocked(subscribe).mockImplementation((onEvent) => {
    emit = onEvent;
    return vi.fn();
  });
  render(<Dashboard user={mockAdmin} />);
  const card = (await screen.findByText('Scheduled', { selector: 'strong' })).closest('li')!;
  expect(within(card).getByText('Last run: No runs yet')).toBeInTheDocument();
  const scheduled = initial.rules.find((rule) => rule.id === 'r3')!;
  const failedRun = {
    id: '2',
    ruleId: scheduled.id,
    triggerType: 'SCHEDULE' as const,
    trigger: scheduled.trigger,
    startedAt: 1_800_000_000,
    parentRunId: null,
    status: 'FAILED' as const,
    actions: [
      {
        ruleId: scheduled.id,
        ruleName: scheduled.name,
        deviceId: 'light-1',
        command: 'turnOff',
        succeeded: false,
        error: 'Light unreachable',
      },
    ],
  };
  act(() =>
    emit({
      type: 'snapshot',
      payload: {
        ...initial,
        rules: [
          {
            ...scheduled,
            condition: { deviceId: 'removed-light', attribute: 'powerOn', equals: true },
            recentRuns: [
              failedRun,
              {
                ...failedRun,
                id: '1',
                status: 'SKIPPED',
                actions: [],
                skipReason: 'Condition source device was removed.',
              },
              { ...failedRun, id: '0', status: 'INCOMPLETE', actions: [] },
            ],
          },
        ],
      },
    }),
  );
  const lastRun = within(card).getByText(/Last run.*Scheduled.*Failed/);
  await userEvent.click(lastRun);
  expect(lastRun.parentElement).toHaveAttribute('open');
  expect(within(card).getByText(/Kitchen.*Failed.*Light unreachable/)).toBeVisible();
  expect(within(card).getByText('Condition source missing (removed-light)')).toBeVisible();
  await userEvent.click(within(card).getByText('Earlier runs'));
  await userEvent.click(within(card).getByText(/Scheduled.*Skipped/));
  expect(within(card).getByText('Condition source device was removed.')).toBeVisible();
  const earlier = within(card).getByText(/Scheduled.*Incomplete/);
  await userEvent.click(earlier);
  expect(earlier.parentElement).toHaveAttribute('open');
  expect(within(card).getByText('The hub stopped before recording the results.')).toBeVisible();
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

  it('previews saved actions in order without sending requests, then runs from the card', async () => {
    let reconnect!: () => void;
    vi.mocked(subscribe).mockImplementation((_, options) => {
      reconnect = () => options?.onReconnecting?.();
      return vi.fn();
    });
    const firstDevice = initial.devices[0]!;
    vi.mocked(api.getDashboard).mockResolvedValue({
      ...initial,
      devices: [
        firstDevice,
        { ...firstDevice, id: 'porch', name: 'Porch', status: 'OFFLINE', powerOn: false },
      ],
      rules: initial.rules.map((rule) =>
        rule.id === 'r1'
          ? {
              ...rule,
              actions: [
                { deviceId: 'porch', command: 'turnOff', params: {} },
                { deviceId: 'light-1', command: 'setBrightness', params: { level: 25 } },
                { deviceId: 'removed', command: 'turnOn', params: {} },
              ],
            }
          : rule,
      ),
    });
    const run = vi.spyOn(api, 'triggerRule').mockResolvedValue({
      fired: ['r1'],
      actions: [],
      truncated: false,
    });
    const command = vi.spyOn(api, 'sendCommand');
    const activity = vi.spyOn(api, 'getDeviceActivity');

    render(<Dashboard user={mockAdmin} />);
    await userEvent.click(await screen.findByRole('button', { name: 'Preview Bedtime' }));
    const preview = within(screen.getByRole('region', { name: 'Preview Bedtime' }));
    expect(preview.getByText(/dashboard snapshot/i)).toBeVisible();
    const rows = preview.getAllByRole('listitem');
    expect(rows).toHaveLength(3);
    expect(rows[0]).toHaveTextContent(/Porch.*Turn off.*Off.*Offline/);
    expect(rows[1]).toHaveTextContent(/Kitchen.*Set brightness.*Level: 25.*On.*80%/);
    expect(rows[2]).toHaveTextContent(/removed.*Turn on.*Missing device/);
    act(() => reconnect());
    expect(rows[1]).toHaveTextContent('May be outdated');
    expect(screen.queryByRole('button', { name: 'Preview Scheduled' })).toBeNull();
    expect(screen.getByRole('button', { name: 'Preview Paused' })).toBeEnabled();
    await userEvent.click(screen.getByRole('button', { name: 'Close preview for Bedtime' }));
    expect(screen.queryByRole('region', { name: 'Preview Bedtime' })).toBeNull();
    expect(api.getDashboard).toHaveBeenCalledTimes(1);
    expect(run).not.toHaveBeenCalled();
    expect(command).not.toHaveBeenCalled();
    expect(activity).not.toHaveBeenCalled();
    expect(screen.getAllByText('Last run: No runs yet')).toHaveLength(3);

    await userEvent.click(screen.getByRole('button', { name: 'Run Bedtime' }));
    expect(run).toHaveBeenCalledExactlyOnceWith('r1');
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
  it('shows the solar offset, local daylight time, and the empty search window', async () => {
    let emit!: Parameters<typeof subscribe>[0];
    vi.mocked(subscribe).mockImplementation((onEvent) => {
      emit = onEvent;
      return vi.fn();
    });
    const rule: AutomationRule = {
      ...initial.rules[2]!,
      trigger: {
        timezone: 'America/Los_Angeles',
        solar: {
          event: 'sunset',
          offsetMinutes: -20,
          weekdays: [0, 6],
          latitude: 34.0522,
          longitude: -118.2437,
        },
      },
      nextRunAt: '2026-03-08T01:34:00Z',
    };
    vi.mocked(api.getDashboard).mockResolvedValue({ ...initial, rules: [rule] });
    render(<Dashboard user={mockAdmin} />);
    expect(await screen.findByText('20 min before sunset')).toBeInTheDocument();
    expect(screen.getByText(/Next run:.*5:34.*America\/Los_Angeles/)).toBeInTheDocument();
    act(() =>
      emit({
        type: 'snapshot',
        payload: { ...initial, rules: [{ ...rule, nextRunAt: '2026-03-09T01:35:00Z' }] },
      }),
    );
    expect(screen.getByText(/Next run:.*6:35.*America\/Los_Angeles/)).toBeInTheDocument();
    act(() =>
      emit({ type: 'snapshot', payload: { ...initial, rules: [{ ...rule, nextRunAt: null }] } }),
    );
    expect(screen.getByText('No matching sunset in the next 366 days')).toBeInTheDocument();
  });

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

describe('delayed routine actions', () => {
  const sequence: AutomationRule = {
    id: 'show',
    name: 'Light show',
    enabled: true,
    triggerType: 'MANUAL',
    trigger: {},
    actions: [
      { deviceId: 'light-1', command: 'setColor', params: { color: '#ff0000' } },
      { deviceId: 'light-1', command: 'setColor', params: { color: '#0000ff' }, delaySeconds: 2 },
      { deviceId: 'light-1', command: 'turnOff', params: {}, delaySeconds: 120 },
    ],
  };

  it('shows each wait in the preview', async () => {
    vi.mocked(api.getDashboard).mockResolvedValue({ ...initial, rules: [sequence] });
    render(<Dashboard user={mockAdmin} />);

    await userEvent.click(await screen.findByRole('button', { name: 'Preview Light show' }));

    const rows = within(screen.getByRole('region', { name: 'Preview Light show' })).getAllByRole(
      'listitem',
    );
    expect(rows[0]).not.toHaveTextContent(/after/);
    expect(rows[1]).toHaveTextContent('2 s after the previous action');
    expect(rows[2]).toHaveTextContent('2 min after the previous action');
  });

  it('says how many actions are still waiting after a manual run', async () => {
    vi.mocked(api.getDashboard).mockResolvedValue({ ...initial, rules: [sequence] });
    vi.spyOn(api, 'triggerRule').mockResolvedValue({
      fired: ['show'],
      actions: [
        {
          ruleId: 'show',
          ruleName: 'Light show',
          deviceId: 'light-1',
          command: 'setColor',
          succeeded: true,
        },
      ],
      truncated: false,
      pendingActions: 2,
    });
    render(<Dashboard user={mockAdmin} />);

    await userEvent.click(await screen.findByRole('button', { name: 'Run Light show' }));

    expect(await screen.findByRole('status')).toHaveTextContent(
      '1 of 1 actions succeeded. 2 more actions are waiting on their delay',
    );
  });

  it('says nothing about waiting actions when none are pending', async () => {
    vi.mocked(api.getDashboard).mockResolvedValue({ ...initial, rules: [sequence] });
    vi.spyOn(api, 'triggerRule').mockResolvedValue({
      fired: ['show'],
      actions: [],
      truncated: false,
      pendingActions: 0,
    });
    render(<Dashboard user={mockAdmin} />);

    await userEvent.click(await screen.findByRole('button', { name: 'Run Light show' }));

    expect(await screen.findByRole('status')).not.toHaveTextContent(/waiting on their delay/);
  });
});

describe('timer routines', () => {
  const timerRule = (overrides: Partial<AutomationRule> = {}): AutomationRule => ({
    id: 't1',
    name: 'Porch timer',
    enabled: true,
    triggerType: 'SCHEDULE',
    trigger: { timer: { mode: 'interval', minutes: 120, startedAt: 1_800_000_000 } },
    actions: [],
    nextRunAt: '2026-12-01T10:00:00Z',
    ...overrides,
  });

  it('summarizes the timer and offers a restart only while it is enabled', async () => {
    vi.mocked(api.getDashboard).mockResolvedValue({
      ...initial,
      rules: [
        timerRule(),
        timerRule({
          id: 't2',
          name: 'Off timer',
          enabled: false,
          trigger: { timer: { mode: 'once', minutes: 45, startedAt: 1_800_000_000 } },
          nextRunAt: null,
        }),
      ],
    });
    render(<Dashboard user={mockAdmin} />);

    expect(await screen.findByText('Every 2 hours')).toBeInTheDocument();
    expect(screen.getByText('Once, 45 minutes after it starts')).toBeInTheDocument();
    expect(screen.getByText(/Next run:/)).toBeInTheDocument();
    expect(screen.getByText('Timer stopped')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Restart timer for Porch timer' })).toBeEnabled();
    expect(screen.queryByRole('button', { name: 'Restart timer for Off timer' })).toBeNull();
    expect(screen.queryByRole('button', { name: 'Run Porch timer' })).toBeNull();
  });

  it('restarts a finished timer and shows the new next run the hub calculated', async () => {
    const finished = timerRule({
      trigger: { timer: { mode: 'once', minutes: 30, startedAt: 1_800_000_000 } },
      nextRunAt: null,
    });
    const restarted = { ...finished, nextRunAt: '2026-12-02T08:30:00Z' };
    vi.mocked(api.getDashboard)
      .mockResolvedValueOnce({ ...initial, rules: [finished] })
      .mockResolvedValue({ ...initial, rules: [restarted] });
    const enable = vi.spyOn(api, 'setRuleEnabled').mockResolvedValue({ id: 't1', enabled: true });
    render(<Dashboard user={mockAdmin} />);

    expect(await screen.findByText('Timer finished')).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Restart timer for Porch timer' }));

    expect(enable).toHaveBeenCalledWith('t1', true);
    expect(await screen.findByText(/Next run:/)).toBeInTheDocument();
    expect(screen.queryByText('Timer finished')).not.toBeInTheDocument();
    expect(screen.getByRole('status')).toHaveTextContent('Timer for Porch timer restarted.');
  });

  it('keeps the timer as it was and says so when the restart fails', async () => {
    vi.mocked(api.getDashboard).mockResolvedValue({ ...initial, rules: [timerRule()] });
    vi.spyOn(api, 'setRuleEnabled').mockRejectedValue(new ApiError(503, 'could not save rule'));
    render(<Dashboard user={mockAdmin} />);

    await userEvent.click(
      await screen.findByRole('button', { name: 'Restart timer for Porch timer' }),
    );

    expect(await screen.findByRole('alert')).toHaveTextContent('could not save rule');
    expect(screen.getByText(/Next run:/)).toBeInTheDocument();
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
