import type {
  AutomationRule,
  Dashboard,
  Device,
  DeviceActivity,
  DeviceRegistration,
  DiscoveredDevice,
  LightGroup,
  LightGroupOutcome,
  LightTimer,
  LoginResponse,
  ProfileChange,
  RoomLayout,
  RuleRun,
  User,
} from '@/types';

/**
 * Thin REST client for the C++ hub. In dev the default base URL is relative so
 * the Vite proxy handles it; VITE_API_BASE_URL overrides it for a deployed UI.
 */
const BASE_URL = import.meta.env.VITE_API_BASE_URL ?? '/api/v1';

const TOKEN_KEY = 'homestr.token';

/** Paths that run before a session exists: no bearer token, and a 401 is not a lost session. */
const PUBLIC_PATHS: readonly string[] = ['/auth/login', '/auth/register'];

export class ApiError extends Error {
  constructor(
    readonly status: number,
    message: string,
  ) {
    super(message);
    this.name = 'ApiError';
  }
}

export const getToken = (): string | null => localStorage.getItem(TOKEN_KEY);

export const setToken = (token: string): void => localStorage.setItem(TOKEN_KEY, token);

export const clearToken = (): void => localStorage.removeItem(TOKEN_KEY);

export function invalidateSession(expectedToken: string | null = getToken()): void {
  if (getToken() === expectedToken) {
    clearToken();
    window.dispatchEvent(new Event('homestr:unauthorized'));
  }
}

async function request<T>(path: string, init: RequestInit = {}): Promise<T> {
  const token = getToken();
  const isPublic = PUBLIC_PATHS.includes(path);
  const headers = new Headers(init.headers);
  headers.set('Accept', 'application/json');
  if (init.body !== undefined) {
    headers.set('Content-Type', 'application/json');
  }
  if (token !== null && !isPublic) {
    headers.set('Authorization', `Bearer ${token}`);
  }

  const response = await fetch(`${BASE_URL}${path}`, { ...init, headers });

  if (response.status === 401 && !isPublic) {
    invalidateSession(token);
  }

  if (response.status === 204) {
    return undefined as T;
  }

  const text = await response.text();
  const body: unknown = text.length > 0 ? JSON.parse(text) : null;

  if (!response.ok) {
    const message =
      typeof body === 'object' && body !== null && 'error' in body
        ? String(body.error)
        : response.statusText;
    throw new ApiError(response.status, message);
  }

  return body as T;
}

export const api = {
  /** POST /auth/login -- stores the bearer token on success. */
  async login(email: string, password: string): Promise<LoginResponse> {
    const result = await request<LoginResponse>('/auth/login', {
      method: 'POST',
      body: JSON.stringify({ email, password }),
    });
    setToken(result.token);
    return result;
  },

  /** POST /auth/register -- creates a member account and stores its bearer token. */
  async register(name: string, email: string, password: string): Promise<LoginResponse> {
    const result = await request<LoginResponse>('/auth/register', {
      method: 'POST',
      body: JSON.stringify({ name, email, password }),
    });
    setToken(result.token);
    return result;
  },

  async logout(): Promise<void> {
    const token = getToken();
    await request<void>('/auth/logout', { method: 'POST' });
    invalidateSession(token);
  },

  me: (): Promise<User> => request<User>('/auth/me'),

  /**
   * PATCH /auth/me -- a password change revokes every session, so the hub returns
   * a fresh token, which replaces the stored one. Without it the session is over.
   */
  async updateProfile(change: ProfileChange): Promise<User> {
    const previous = getToken();
    const result = await request<{ user: User; token?: string }>('/auth/me', {
      method: 'PATCH',
      body: JSON.stringify(change),
    });
    if (result.token !== undefined) {
      setToken(result.token);
    } else if (change.newPassword !== undefined) {
      invalidateSession(previous);
    }
    return result.user;
  },

  /** DELETE /auth/me -- ends the session once the account is gone. */
  async deleteAccount(password: string): Promise<void> {
    const token = getToken();
    await request<void>('/auth/me', { method: 'DELETE', body: JSON.stringify({ password }) });
    invalidateSession(token);
  },

  getDashboard: (): Promise<Dashboard> => request<Dashboard>('/dashboard'),

  createRoom: (name: string, floor: string): Promise<RoomLayout> =>
    request<RoomLayout>('/rooms', {
      method: 'POST',
      body: JSON.stringify({ name, floor }),
    }),

  updateRoom: (id: string, name: string, floor: string): Promise<RoomLayout> =>
    request<RoomLayout>(`/rooms/${encodeURIComponent(id)}`, {
      method: 'PATCH',
      body: JSON.stringify({ name, floor }),
    }),

  deleteRoom: (id: string): Promise<RoomLayout> =>
    request<RoomLayout>(`/rooms/${encodeURIComponent(id)}`, { method: 'DELETE' }),

  assignDeviceRoom: (deviceId: string, roomId: string | null): Promise<RoomLayout> =>
    request<RoomLayout>(`/devices/${encodeURIComponent(deviceId)}/room`, {
      method: 'PUT',
      body: JSON.stringify({ roomId }),
    }),

  turnOffLightGroup: (group: LightGroup): Promise<{ results: LightGroupOutcome[] }> =>
    request('/light-groups/off', {
      method: 'POST',
      body: JSON.stringify(group),
    }),

  async listDevices(): Promise<Device[]> {
    const { devices } = await request<{ devices: Device[] }>('/devices');
    return devices;
  },

  getDevice: (deviceId: string): Promise<Device> =>
    request<Device>(`/devices/${encodeURIComponent(deviceId)}`),

  createLightTimer: (deviceId: string, durationSeconds: number): Promise<LightTimer> =>
    request<LightTimer>(`/devices/${encodeURIComponent(deviceId)}/timer`, {
      method: 'POST',
      body: JSON.stringify({ durationSeconds }),
    }),

  cancelLightTimer: (deviceId: string, timerId: string): Promise<LightTimer> =>
    request<LightTimer>(
      `/devices/${encodeURIComponent(deviceId)}/timer/${encodeURIComponent(timerId)}/cancel`,
      { method: 'POST' },
    ),

  async getDeviceActivity(deviceId: string): Promise<DeviceActivity[]> {
    const { events } = await request<{ events: DeviceActivity[] }>(
      `/devices/${encodeURIComponent(deviceId)}/activity`,
    );
    return events;
  },

  /** GET /devices/discover -- unregistered devices seen on the LAN. */
  async discover(): Promise<DiscoveredDevice[]> {
    const { discovered } = await request<{ discovered: DiscoveredDevice[] }>('/devices/discover');
    return discovered;
  },

  pairHueBridge: (deviceId: string): Promise<Dashboard> =>
    request<Dashboard>(`/devices/${encodeURIComponent(deviceId)}/pair`, { method: 'POST' }),

  registerDevice: (
    device:
      | DeviceRegistration
      | (Omit<DeviceRegistration, 'id'> & {
          type: 'speaker';
          metadata: { driver: 'esphome' };
        }),
  ): Promise<{ registered: string }> =>
    request<{ registered: string }>('/devices', {
      method: 'POST',
      body: JSON.stringify(device),
    }),

  /** PATCH /devices/{id} -- admin only; returns the renamed device. */
  renameDevice: (deviceId: string, name: string): Promise<Device> =>
    request<Device>(`/devices/${encodeURIComponent(deviceId)}`, {
      method: 'PATCH',
      body: JSON.stringify({ name }),
    }),

  unregisterDevice: (deviceId: string): Promise<void> =>
    request<void>(`/devices/${encodeURIComponent(deviceId)}`, { method: 'DELETE' }),

  /** POST /devices/{id}/commands -- returns the device's new state. */
  sendCommand: (
    deviceId: string,
    command: string,
    params: Record<string, unknown> = {},
  ): Promise<Device> =>
    request<Device>(`/devices/${encodeURIComponent(deviceId)}/commands`, {
      method: 'POST',
      body: JSON.stringify({ command, params }),
    }),

  async listRules(): Promise<AutomationRule[]> {
    const { rules } = await request<{ rules: AutomationRule[] }>('/rules');
    return rules;
  },

  createRule: (
    rule: Omit<AutomationRule, 'enabled'> & { enabled?: boolean },
  ): Promise<AutomationRule> =>
    request<AutomationRule>('/rules', { method: 'POST', body: JSON.stringify(rule) }),

  updateRule: (
    ruleId: string,
    definition: Pick<AutomationRule, 'name' | 'triggerType' | 'trigger' | 'condition' | 'actions'>,
  ): Promise<AutomationRule> =>
    request<AutomationRule>(`/rules/${encodeURIComponent(ruleId)}`, {
      method: 'PUT',
      body: JSON.stringify(definition),
    }),

  setRuleEnabled: (ruleId: string, enabled: boolean): Promise<{ id: string; enabled: boolean }> =>
    request<{ id: string; enabled: boolean }>(`/rules/${encodeURIComponent(ruleId)}/enabled`, {
      method: 'PUT',
      body: JSON.stringify({ enabled }),
    }),

  deleteRule: (ruleId: string): Promise<void> =>
    request<void>(`/rules/${encodeURIComponent(ruleId)}`, { method: 'DELETE' }),

  triggerRule: (ruleId: string): Promise<RuleRun> =>
    request<RuleRun>(`/rules/${encodeURIComponent(ruleId)}/trigger`, {
      method: 'POST',
    }),
};
