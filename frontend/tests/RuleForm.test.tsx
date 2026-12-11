import { act, fireEvent, render, screen, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';

import { api, ApiError } from '@/api/client';
import { RuleForm } from '@/components/RuleForm';
import type { AutomationRule, Device } from '@/types';

const devices: Device[] = [
  {
    id: 'light-1',
    name: 'Kitchen light',
    ipAddress: '127.0.0.1',
    type: 'light',
    status: 'ONLINE',
    powerOn: true,
    brightness: 80,
    color: '#ffffff',
  },
  {
    id: 'speaker-1',
    name: 'Speaker',
    ipAddress: '127.0.0.2',
    type: 'speaker',
    status: 'ONLINE',
    powerOn: true,
    connected: true,
    volume: 30,
    playbackState: 'PLAYING',
    currentTrack: '',
  },
  {
    id: 'relay-1',
    name: 'Relay',
    ipAddress: '127.0.0.3',
    type: 'generic',
    status: 'OFFLINE',
    powerOn: false,
  },
];

const action = (number: number) => within(screen.getByRole('group', { name: `Action ${number}` }));

function setup() {
  const onSaved = vi.fn();
  const onCancel = vi.fn();
  const create = vi
    .spyOn(api, 'createRule')
    .mockImplementation((rule) => Promise.resolve({ ...rule, enabled: rule.enabled ?? true }));
  render(<RuleForm devices={devices} onSaved={onSaved} onCancel={onCancel} />);
  return { create, onSaved, onCancel };
}

it('saves a typed condition independently of the device-state trigger', async () => {
  const { create } = setup();
  await userEvent.type(screen.getByLabelText('Routine name'), 'Watch the kitchen');
  await userEvent.selectOptions(screen.getByLabelText('When to run'), 'DEVICE_STATE');
  await userEvent.selectOptions(screen.getByLabelText('Trigger device'), 'light-1');
  await userEvent.click(screen.getByLabelText('Only run if'));
  await userEvent.selectOptions(screen.getByLabelText('Condition device'), 'speaker-1');
  await userEvent.selectOptions(screen.getByLabelText('Condition property'), 'volume');
  fireEvent.change(screen.getByLabelText('Equals'), { target: { value: '30' } });
  await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
  await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
  expect(create).toHaveBeenCalledWith(
    expect.objectContaining({
      trigger: { deviceId: 'light-1', attribute: 'powerOn', equals: true },
      condition: { deviceId: 'speaker-1', attribute: 'volume', equals: 30 },
    }),
  );
});

it('shows a removed condition source and lets an editor clear it', async () => {
  const rule: AutomationRule = {
    id: 'bedtime',
    name: 'Bedtime',
    enabled: true,
    triggerType: 'SCHEDULE',
    trigger: { cron: '0 22 * * *' },
    condition: { deviceId: 'removed-light', attribute: 'powerOn', equals: true },
    actions: [{ deviceId: 'light-1', command: 'turnOff', params: {} }],
  };
  const update = vi.spyOn(api, 'updateRule').mockResolvedValue({ ...rule, condition: null });
  render(<RuleForm devices={devices} rule={rule} onSaved={vi.fn()} onCancel={vi.fn()} />);
  expect(screen.getByLabelText('Condition device')).toHaveDisplayValue(
    'Missing device (removed-light)',
  );
  await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
  expect(update).not.toHaveBeenCalled();
  expect(screen.getByRole('alert')).toHaveTextContent('Select a condition device and property.');
  await userEvent.click(screen.getByLabelText('Only run if'));
  await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
  expect(update).toHaveBeenCalledOnce();
  expect(update.mock.calls[0]?.[1]).not.toHaveProperty('condition');
});

describe('timer routines', () => {
  const chooseTimer = async (): Promise<void> => {
    await userEvent.selectOptions(screen.getByLabelText('When to run'), 'SCHEDULE');
    await userEvent.selectOptions(screen.getByLabelText('Schedule type'), 'timer');
  };

  it('saves a repeating timer in minutes without a timezone, days or start time', async () => {
    const { create } = setup();
    await userEvent.type(screen.getByLabelText('Routine name'), 'Hourly check');
    await chooseTimer();
    expect(screen.queryByLabelText('Timezone')).not.toBeInTheDocument();
    expect(screen.queryByRole('group', { name: 'Days' })).not.toBeInTheDocument();
    await userEvent.selectOptions(screen.getByLabelText('Timer type'), 'interval');
    await userEvent.clear(screen.getByLabelText('Repeat every'));
    await userEvent.type(screen.getByLabelText('Repeat every'), '2');
    await userEvent.selectOptions(screen.getByLabelText('Timer unit'), 'hours');
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));

    expect(create).toHaveBeenCalledOnce();
    expect(create.mock.calls[0]?.[0]).toMatchObject({
      triggerType: 'SCHEDULE',
      trigger: { timer: { mode: 'interval', minutes: 120 } },
    });
    expect(create.mock.calls[0]?.[0].trigger).not.toHaveProperty('cron');
    expect(create.mock.calls[0]?.[0].trigger).not.toHaveProperty('timezone');
  });

  it('defaults to running once after a delay', async () => {
    const { create } = setup();
    await userEvent.type(screen.getByLabelText('Routine name'), 'Soon');
    await chooseTimer();
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));

    expect(create.mock.calls[0]?.[0].trigger).toEqual({ timer: { mode: 'once', minutes: 30 } });
  });

  it.each([['0'], ['1.5'], ['31'], ['']])('rejects a timer length of %s days', async (amount) => {
    const { create } = setup();
    await userEvent.type(screen.getByLabelText('Routine name'), 'Bad timer');
    await chooseTimer();
    await userEvent.selectOptions(screen.getByLabelText('Timer unit'), 'days');
    fireEvent.change(screen.getByLabelText('Run after'), { target: { value: amount } });
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));

    expect(screen.getByRole('alert')).toHaveTextContent('Enter a whole number for the timer');
    expect(create).not.toHaveBeenCalled();
  });

  it('shows a saved timer in its own units and drops the hub-owned start when saving', async () => {
    const rule: AutomationRule = {
      id: 'tea',
      name: 'Tea',
      enabled: true,
      triggerType: 'SCHEDULE',
      trigger: { timer: { mode: 'interval', minutes: 180, startedAt: 1_800_000_000 } },
      actions: [{ deviceId: 'light-1', command: 'turnOn', params: {} }],
    };
    const update = vi.spyOn(api, 'updateRule').mockResolvedValue(rule);
    render(<RuleForm devices={devices} rule={rule} onSaved={vi.fn()} onCancel={vi.fn()} />);

    expect(screen.getByLabelText('Schedule type')).toHaveDisplayValue('Timer');
    expect(screen.getByLabelText('Timer type')).toHaveDisplayValue('Repeat every');
    expect(screen.getByLabelText('Repeat every')).toHaveValue(3);
    expect(screen.getByLabelText('Timer unit')).toHaveDisplayValue('hours');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));

    expect(update.mock.calls[0]?.[1].trigger).toEqual({
      timer: { mode: 'interval', minutes: 180 },
    });
  });

  it('turns a clock schedule into a timer without keeping its cron or timezone', async () => {
    const rule: AutomationRule = {
      id: 'bedtime',
      name: 'Bedtime',
      enabled: true,
      triggerType: 'SCHEDULE',
      trigger: { cron: '0 22 * * *', timezone: 'America/Los_Angeles' },
      actions: [{ deviceId: 'light-1', command: 'turnOff', params: {} }],
    };
    const update = vi.spyOn(api, 'updateRule').mockResolvedValue(rule);
    render(<RuleForm devices={devices} rule={rule} onSaved={vi.fn()} onCancel={vi.fn()} />);

    await userEvent.selectOptions(screen.getByLabelText('Schedule type'), 'timer');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));

    expect(update.mock.calls[0]?.[1].trigger).toEqual({ timer: { mode: 'once', minutes: 30 } });
  });

  it('turns a timer back into a clock schedule without its timer', async () => {
    const rule: AutomationRule = {
      id: 'tea',
      name: 'Tea',
      enabled: true,
      triggerType: 'SCHEDULE',
      trigger: { timer: { mode: 'once', minutes: 10, startedAt: 1_800_000_000 } },
      actions: [{ deviceId: 'light-1', command: 'turnOn', params: {} }],
    };
    const update = vi.spyOn(api, 'updateRule').mockResolvedValue(rule);
    render(<RuleForm devices={devices} rule={rule} onSaved={vi.fn()} onCancel={vi.fn()} />);

    await userEvent.selectOptions(screen.getByLabelText('Schedule type'), 'clock');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));

    const trigger = update.mock.calls[0]?.[1].trigger;
    expect(trigger).not.toHaveProperty('timer');
    expect(trigger).toHaveProperty('cron');
  });
});

describe('delayed actions', () => {
  async function addColorAction(number: number, color: string): Promise<void> {
    if (number > 1) {
      await userEvent.click(screen.getByRole('button', { name: 'Add action' }));
    }
    await userEvent.selectOptions(action(number).getByLabelText('Device'), 'light-1');
    await userEvent.selectOptions(action(number).getByLabelText('Command'), 'setColor');
    fireEvent.change(action(number).getByLabelText('Color'), { target: { value: color } });
  }

  it('saves a wait before each later action, counted from the one before', async () => {
    const { create } = setup();
    await userEvent.type(screen.getByLabelText('Routine name'), 'Police lights');
    await addColorAction(1, '#ff0000');
    await addColorAction(2, '#0000ff');
    await addColorAction(3, '#ff0000');
    expect(action(1).getByLabelText('Wait before running (seconds)')).toHaveValue(0);
    fireEvent.change(action(2).getByLabelText('Wait before running (seconds)'), {
      target: { value: '2' },
    });
    fireEvent.change(action(3).getByLabelText('Wait before running (seconds)'), {
      target: { value: '2' },
    });
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));

    expect(create.mock.calls[0]?.[0].actions).toEqual([
      { deviceId: 'light-1', command: 'setColor', params: { color: '#ff0000' } },
      { deviceId: 'light-1', command: 'setColor', params: { color: '#0000ff' }, delaySeconds: 2 },
      { deviceId: 'light-1', command: 'setColor', params: { color: '#ff0000' }, delaySeconds: 2 },
    ]);
  });

  it('explains what the wait counts from', async () => {
    setup();
    await userEvent.click(screen.getByRole('button', { name: 'Add action' }));

    expect(
      within(screen.getByRole('group', { name: 'Action 1' })).getByText(/when the routine starts/),
    ).toBeInTheDocument();
    expect(
      within(screen.getByRole('group', { name: 'Action 2' })).getByText(
        /when the previous action runs/,
      ),
    ).toBeInTheDocument();
  });

  it.each([['-1'], ['1.5'], ['3601'], ['']])('rejects a wait of %s seconds', async (delay) => {
    const { create } = setup();
    await userEvent.type(screen.getByLabelText('Routine name'), 'Bad wait');
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
    fireEvent.change(action(1).getByLabelText('Wait before running (seconds)'), {
      target: { value: delay },
    });
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));

    expect(screen.getByRole('alert')).toHaveTextContent('Action 1: enter a wait of 0 to 3600');
    expect(create).not.toHaveBeenCalled();
  });

  it('shows a saved wait, and clearing it saves the action without one', async () => {
    const rule: AutomationRule = {
      id: 'show',
      name: 'Show',
      enabled: true,
      triggerType: 'MANUAL',
      trigger: {},
      actions: [
        { deviceId: 'light-1', command: 'turnOn', params: {} },
        { deviceId: 'light-1', command: 'turnOff', params: {}, delaySeconds: 90 },
      ],
    };
    const update = vi.spyOn(api, 'updateRule').mockResolvedValue(rule);
    render(<RuleForm devices={devices} rule={rule} onSaved={vi.fn()} onCancel={vi.fn()} />);

    expect(action(2).getByLabelText('Wait before running (seconds)')).toHaveValue(90);
    fireEvent.change(action(2).getByLabelText('Wait before running (seconds)'), {
      target: { value: '0' },
    });
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));

    expect(update.mock.calls[0]?.[1].actions?.[1]).toEqual({
      deviceId: 'light-1',
      command: 'turnOff',
      params: {},
    });
  });
});

describe('manual routine creation', () => {
  it('saves trimmed names, supported parameters, and the chosen action order', async () => {
    const { create, onSaved } = setup();
    await userEvent.type(screen.getByLabelText('Routine name'), '  Leaving home  ');
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
    await userEvent.selectOptions(action(1).getByLabelText('Command'), 'setBrightness');
    await userEvent.clear(action(1).getByLabelText('Brightness'));
    await userEvent.type(action(1).getByLabelText('Brightness'), '15');
    await userEvent.click(screen.getByRole('button', { name: 'Add action' }));
    await userEvent.selectOptions(action(2).getByLabelText('Device'), 'speaker-1');
    await userEvent.selectOptions(action(2).getByLabelText('Command'), 'pause');
    await userEvent.click(screen.getByRole('button', { name: 'Move action 2 up' }));
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(create).toHaveBeenCalledWith({
      id: expect.stringMatching(/^[0-9a-f-]{36}$/) as string,
      name: 'Leaving home',
      enabled: true,
      triggerType: 'MANUAL',
      trigger: {},
      actions: [
        { deviceId: 'speaker-1', command: 'pause', params: {} },
        { deviceId: 'light-1', command: 'setBrightness', params: { level: 15 } },
      ],
    });
    expect(onSaved).toHaveBeenCalledOnce();
  });

  it('limits commands to the selected device and clears incompatible settings', async () => {
    setup();
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
    await userEvent.selectOptions(action(1).getByLabelText('Command'), 'setColor');
    expect(action(1).getByLabelText('Color')).toBeInTheDocument();
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'relay-1');
    expect(action(1).queryByLabelText('Color')).not.toBeInTheDocument();
    expect(
      action(1)
        .getAllByRole('option')
        .filter((entry) => entry.closest('select')?.getAttribute('name') === 'command')
        .map((entry) => entry.textContent),
    ).toEqual(['Turn on', 'Turn off']);
    expect(screen.getByText(/Offline devices may not respond/)).toBeInTheDocument();
  });

  it('validates missing targets, whitespace names, and invalid numeric values', async () => {
    const { create } = setup();
    await userEvent.type(screen.getByLabelText('Routine name'), '   ');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(screen.getByRole('alert')).toHaveTextContent('Enter a routine name');
    await userEvent.type(screen.getByLabelText('Routine name'), 'Bedtime');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(screen.getByRole('alert')).toHaveTextContent('Action 1: select a device');
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
    await userEvent.selectOptions(action(1).getByLabelText('Command'), 'setBrightness');
    await userEvent.clear(action(1).getByLabelText('Brightness'));
    await userEvent.type(action(1).getByLabelText('Brightness'), '101');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(screen.getByRole('alert')).toHaveTextContent('whole number from 0 to 100');
    expect(create).not.toHaveBeenCalled();
  });

  it('removes an action without losing the remaining configuration', async () => {
    setup();
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
    await userEvent.click(screen.getByRole('button', { name: 'Add action' }));
    await userEvent.selectOptions(action(2).getByLabelText('Device'), 'speaker-1');
    await userEvent.click(screen.getByRole('button', { name: 'Remove action 1' }));
    expect(action(1).getByLabelText('Device')).toHaveValue('speaker-1');
    expect(screen.queryByRole('group', { name: 'Action 2' })).not.toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Remove action 1' })).toBeDisabled();
  });

  it('retains the draft after a failed save and allows retrying', async () => {
    const { create, onSaved } = setup();
    create.mockRejectedValueOnce(new ApiError(503, 'could not save rule'));
    await userEvent.type(screen.getByLabelText('Routine name'), 'Bedtime');
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('could not save rule');
    expect(screen.getByLabelText('Routine name')).toHaveValue('Bedtime');
    expect(onSaved).not.toHaveBeenCalled();
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(onSaved).toHaveBeenCalledOnce();
  });

  it.each([
    {
      device: 'light-1',
      command: 'setColor',
      label: 'Color',
      value: '#123abc',
      params: { color: '#123abc' },
    },
    {
      device: 'speaker-1',
      command: 'setVolume',
      label: 'Volume',
      value: '0',
      params: { level: 0 },
    },
    {
      device: 'speaker-1',
      command: 'play',
      label: 'Track (optional)',
      value: '  Evening music  ',
      params: { track: 'Evening music' },
    },
  ])(
    'saves $command with its command settings',
    async ({ device, command, label, value, params }) => {
      const { create } = setup();
      await userEvent.type(screen.getByLabelText('Routine name'), 'Settings');
      await userEvent.selectOptions(action(1).getByLabelText('Device'), device);
      await userEvent.selectOptions(action(1).getByLabelText('Command'), command);
      fireEvent.change(action(1).getByLabelText(label), { target: { value } });
      await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
      expect(create.mock.calls[0]?.[0].actions).toEqual([{ deviceId: device, command, params }]);
    },
  );

  it('prevents repeat submissions and changes while a save is pending', async () => {
    const { create, onSaved } = setup();
    let resolve!: (rule: AutomationRule) => void;
    const response = new Promise<AutomationRule>((done) => {
      resolve = done;
    });
    create.mockReturnValue(response);
    await userEvent.type(screen.getByLabelText('Routine name'), 'Bedtime');
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(screen.getByLabelText('Routine name')).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Cancel' })).toBeDisabled();
    await userEvent.click(screen.getByRole('button', { name: 'Saving…' }));
    expect(create).toHaveBeenCalledOnce();
    const submitted = create.mock.calls[0]?.[0];
    if (submitted === undefined) {
      throw new Error('No request submitted');
    }
    await act(async () => {
      resolve({ ...submitted, enabled: true });
      await response;
    });
    expect(onSaved).toHaveBeenCalledOnce();
    expect(screen.getByRole('button', { name: 'Save routine' })).toBeEnabled();
  });

  it('cancels without sending a request', async () => {
    const { create, onCancel } = setup();
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(onCancel).toHaveBeenCalledOnce();
    expect(create).not.toHaveBeenCalled();
  });
});

describe('automatic routine triggers', () => {
  it('loads an existing weekday schedule and saves the changed time', async () => {
    const rule: AutomationRule = {
      id: 'night',
      name: 'Bedtime',
      enabled: false,
      triggerType: 'SCHEDULE',
      trigger: { cron: '15 21 * * 1,3,5', timezone: 'UTC' },
      actions: [{ deviceId: 'light-1', command: 'turnOff', params: {} }],
    };
    const update = vi.spyOn(api, 'updateRule').mockResolvedValue(rule);
    render(<RuleForm devices={devices} rule={rule} onSaved={vi.fn()} onCancel={vi.fn()} />);
    expect(screen.getByLabelText('Time')).toHaveValue('21:15');
    expect(screen.getByLabelText('Monday')).toBeChecked();
    expect(screen.getByLabelText('Tuesday')).not.toBeChecked();
    fireEvent.change(screen.getByLabelText('Time'), { target: { value: '22:30' } });
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(update).toHaveBeenCalledWith('night', {
      name: 'Bedtime',
      triggerType: 'SCHEDULE',
      trigger: { cron: '30 22 * * 1,3,5', timezone: 'UTC' },
      actions: rule.actions,
    });
  });

  it('creates a timezone-aware weekday schedule', async () => {
    const { create } = setup();
    await userEvent.type(screen.getByLabelText('Routine name'), 'Weekday bedtime');
    await userEvent.selectOptions(screen.getByLabelText('When to run'), 'SCHEDULE');
    fireEvent.change(screen.getByLabelText('Time'), { target: { value: '22:30' } });
    fireEvent.change(screen.getByLabelText('Timezone'), {
      target: { value: 'America/Los_Angeles' },
    });
    await userEvent.click(screen.getByLabelText('Sunday'));
    await userEvent.click(screen.getByLabelText('Saturday'));
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(create.mock.calls[0]?.[0]).toMatchObject({
      triggerType: 'SCHEDULE',
      trigger: { cron: '30 22 * * 1,2,3,4,5', timezone: 'America/Los_Angeles' },
    });
  });

  it('switches a fixed schedule to sunset and saves the coordinates and signed offset', async () => {
    const rule: AutomationRule = {
      id: 'porch',
      name: 'Porch light',
      enabled: true,
      triggerType: 'SCHEDULE',
      trigger: { cron: '0 18 * * 1', timezone: 'America/Los_Angeles' },
      actions: [{ deviceId: 'light-1', command: 'turnOn', params: {} }],
    };
    const update = vi.spyOn(api, 'updateRule').mockResolvedValue(rule);
    render(<RuleForm devices={devices} rule={rule} onSaved={vi.fn()} onCancel={vi.fn()} />);
    await userEvent.selectOptions(screen.getByLabelText('Schedule type'), 'solar');
    fireEvent.change(screen.getByLabelText('Latitude'), { target: { value: '34.0522' } });
    fireEvent.change(screen.getByLabelText('Longitude'), { target: { value: '-118.2437' } });
    fireEvent.change(screen.getByLabelText('Offset (minutes)'), { target: { value: '-20' } });
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(update).toHaveBeenCalledWith('porch', {
      name: rule.name,
      triggerType: 'SCHEDULE',
      trigger: {
        timezone: 'America/Los_Angeles',
        solar: {
          event: 'sunset',
          offsetMinutes: -20,
          weekdays: [1],
          latitude: 34.0522,
          longitude: -118.2437,
        },
      },
      actions: rule.actions,
    });
  });

  it('loads the saved solar settings and can switch to a fixed schedule', async () => {
    const rule: AutomationRule = {
      id: 'porch',
      name: 'Porch light',
      enabled: false,
      triggerType: 'SCHEDULE',
      trigger: {
        timezone: 'UTC',
        solar: { event: 'sunrise', offsetMinutes: 20, weekdays: [2], latitude: 0, longitude: 0 },
      },
      actions: [{ deviceId: 'light-1', command: 'turnOn', params: {} }],
    };
    const update = vi.spyOn(api, 'updateRule').mockResolvedValue(rule);
    render(<RuleForm devices={devices} rule={rule} onSaved={vi.fn()} onCancel={vi.fn()} />);
    expect(screen.getByLabelText('Solar event')).toHaveValue('sunrise');
    expect(screen.getByLabelText('Offset (minutes)')).toHaveValue(20);
    expect(screen.getByLabelText('Latitude')).toHaveValue(0);
    expect(screen.getByLabelText('Longitude')).toHaveValue(0);
    expect(screen.getByLabelText('Tuesday')).toBeChecked();
    await userEvent.selectOptions(screen.getByLabelText('Schedule type'), 'clock');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(update).toHaveBeenCalledWith('porch', {
      name: rule.name,
      triggerType: 'SCHEDULE',
      trigger: { timezone: 'UTC', cron: '0 22 * * 2' },
      actions: rule.actions,
    });
  });

  it('rejects invalid timezones and an empty weekday selection', async () => {
    const { create } = setup();
    await userEvent.type(screen.getByLabelText('Routine name'), 'Invalid schedule');
    await userEvent.selectOptions(screen.getByLabelText('When to run'), 'SCHEDULE');
    fireEvent.change(screen.getByLabelText('Time'), { target: { value: '22:00' } });
    fireEvent.change(screen.getByLabelText('Timezone'), { target: { value: 'No/Zone' } });
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(screen.getByRole('alert')).toHaveTextContent('valid timezone');
    fireEvent.change(screen.getByLabelText('Timezone'), { target: { value: 'UTC' } });
    for (const day of [
      'Sunday',
      'Monday',
      'Tuesday',
      'Wednesday',
      'Thursday',
      'Friday',
      'Saturday',
    ]) {
      await userEvent.click(screen.getByLabelText(day));
    }
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(screen.getByRole('alert')).toHaveTextContent('at least one day');
    expect(create).not.toHaveBeenCalled();
  });

  it('creates typed state conditions and only offers properties of the source device', async () => {
    const { create } = setup();
    await userEvent.type(screen.getByLabelText('Routine name'), 'Follow the light');
    await userEvent.selectOptions(screen.getByLabelText('When to run'), 'DEVICE_STATE');
    await userEvent.selectOptions(screen.getByLabelText('Trigger device'), 'light-1');
    expect(
      within(screen.getByLabelText('Property')).queryByRole('option', { name: 'Volume' }),
    ).not.toBeInTheDocument();
    await userEvent.selectOptions(screen.getByLabelText('Becomes'), 'true');
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'speaker-1');
    await userEvent.selectOptions(action(1).getByLabelText('Command'), 'play');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(create.mock.calls[0]?.[0]).toMatchObject({
      triggerType: 'DEVICE_STATE',
      trigger: { deviceId: 'light-1', attribute: 'powerOn', equals: true },
    });
  });

  it('validates numeric state conditions and saves numbers without coercing them to strings', async () => {
    const { create } = setup();
    await userEvent.type(screen.getByLabelText('Routine name'), 'Quiet mode');
    await userEvent.selectOptions(screen.getByLabelText('When to run'), 'DEVICE_STATE');
    await userEvent.selectOptions(screen.getByLabelText('Trigger device'), 'speaker-1');
    await userEvent.selectOptions(screen.getByLabelText('Property'), 'volume');
    fireEvent.change(screen.getByLabelText('Becomes'), { target: { value: '101' } });
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(screen.getByRole('alert')).toHaveTextContent('whole number from 0 to 100');
    fireEvent.change(screen.getByLabelText('Becomes'), { target: { value: '0' } });
    await userEvent.selectOptions(action(1).getByLabelText('Device'), 'light-1');
    await userEvent.click(screen.getByRole('button', { name: 'Save routine' }));
    expect(create.mock.calls[0]?.[0].trigger.equals).toBe(0);
  });
});
