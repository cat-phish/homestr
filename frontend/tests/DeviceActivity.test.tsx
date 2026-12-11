import { render, screen, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';

import { api } from '@/api/client';
import { DeviceActivity } from '@/components/DeviceActivity';
import type { DeviceActivity as ActivityEntry, Light } from '@/types';

const light: Light = {
  id: 'light-1',
  name: 'Kitchen Ceiling',
  ipAddress: '192.168.1.40',
  type: 'light',
  status: 'ONLINE',
  powerOn: true,
  brightness: 42,
  color: '#FFAA00',
};

const entries = (count: number): ActivityEntry[] =>
  Array.from({ length: count }, (_, index) => ({
    id: String(count - index),
    occurredAt: 1_800_000_000 - index * 60,
    actorType: 'USER',
    actorName: 'Ada',
    command: 'turnOn',
    succeeded: true,
  }));

beforeEach(() => {
  vi.restoreAllMocks();
});

describe('DeviceActivity', () => {
  it('lists every returned entry, newest first, in one focusable scroll area', async () => {
    vi.spyOn(api, 'getDeviceActivity').mockResolvedValue(entries(35));
    render(<DeviceActivity device={light} />);

    await userEvent.click(screen.getByRole('button', { name: 'Activity for Kitchen Ceiling' }));

    const region = await screen.findByRole('region', {
      name: 'Activity history for Kitchen Ceiling',
    });
    expect(region).toHaveAttribute('tabindex', '0');
    expect(region).toHaveClass('device-activity__scroll');
    const items = within(region).getAllByRole('listitem');
    expect(items).toHaveLength(35);
    const times = items.map((item) => item.querySelector('time')?.getAttribute('datetime') ?? '');
    expect(times).toEqual([...times].sort().reverse());
  });

  it('shows no scroll area when there is no activity', async () => {
    vi.spyOn(api, 'getDeviceActivity').mockResolvedValue([]);
    render(<DeviceActivity device={light} />);

    await userEvent.click(screen.getByRole('button', { name: 'Activity for Kitchen Ceiling' }));

    expect(await screen.findByText('No activity yet.')).toBeInTheDocument();
    expect(screen.queryByRole('region')).not.toBeInTheDocument();
  });
});
