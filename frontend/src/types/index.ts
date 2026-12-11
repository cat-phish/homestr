/**
 * Transport types mirroring the backend payloads in specs/api-spec.yaml.
 * Change the spec first, then these types, then the components (SDD).
 */

export type Role = 'user' | 'admin';

export type DeviceStatus = 'ONLINE' | 'OFFLINE' | 'ERROR';

export type DeviceType = 'light' | 'speaker' | 'generic';

export type PlaybackState = 'PLAYING' | 'PAUSED' | 'STOPPED';

export type TriggerType = 'SCHEDULE' | 'DEVICE_STATE' | 'MANUAL';

export interface User {
  id: string;
  name: string;
  email: string;
  role: Role;
}

export interface LoginResponse {
  token: string;
  user: User;
}

/** Fields of `PATCH /auth/me`; `currentPassword` is needed for email and password changes. */
export interface ProfileChange {
  name?: string;
  email?: string;
  newPassword?: string;
  currentPassword?: string;
}

interface DeviceBase {
  id: string;
  name: string;
  ipAddress: string;
  status: DeviceStatus;
  powerOn: boolean;
}

export interface Light extends DeviceBase {
  type: 'light';
  brightness: number;
  color: string;
}

export interface SmartSpeaker extends DeviceBase {
  type: 'speaker';
  driver?: 'esphome';
  muted?: boolean;
  supportsPause?: boolean;
  supportsResume?: boolean;
  supportsStop?: boolean;
  supportsMute?: boolean;
  connected: boolean;
  volume: number;
  playbackState: PlaybackState;
  currentTrack: string;
}

export interface GenericDevice extends DeviceBase {
  type: 'generic';
  driver?: 'hue-bridge';
}

/** Discriminated on `type`, matching SmartDevice::type() in the backend. */
export type Device = Light | SmartSpeaker | GenericDevice;

export interface RuleAction {
  deviceId: string;
  command: string;
  params: Record<string, unknown>;
  /** Seconds to wait before this action; absent means 0. */
  delaySeconds?: number;
}

export interface SolarSchedule {
  event: 'sunrise' | 'sunset';
  offsetMinutes: number;
  weekdays: number[];
  latitude: number;
  longitude: number;
}

/** A run after (`once`) or every (`interval`) `minutes`; the hub sets `startedAt`. */
export interface TimerSchedule {
  mode: 'once' | 'interval';
  minutes: number;
  startedAt?: number;
}

export interface RuleCondition {
  deviceId: string;
  attribute: string;
  equals: string | number | boolean;
}

export interface AutomationRule {
  id: string;
  name: string;
  enabled: boolean;
  triggerType: TriggerType;
  trigger: Record<string, unknown> & { solar?: SolarSchedule; timer?: TimerSchedule };
  condition?: RuleCondition | null;
  actions: RuleAction[];
  nextRunAt?: string | null;
  recentRuns?: AutomationRun[] | null;
}

export interface RuleActionOutcome {
  ruleId: string;
  ruleName: string;
  deviceId: string;
  command: string;
  succeeded: boolean;
  error?: string;
}

export interface RuleRun {
  fired: string[];
  actions: RuleActionOutcome[];
  truncated: boolean;
  /** Actions still waiting on their delay; absent from older hubs. */
  pendingActions?: number;
}

export interface AutomationRun {
  id: string;
  ruleId: string;
  triggerType: TriggerType;
  trigger: Record<string, unknown>;
  startedAt: number;
  status: 'RUNNING' | 'SUCCEEDED' | 'FAILED' | 'TRUNCATED' | 'INCOMPLETE' | 'SKIPPED';
  skipReason?: string | null;
  parentRunId: string | null;
  actions: RuleActionOutcome[];
}

export interface DeviceActivity {
  id: string;
  occurredAt: number;
  actorType: 'USER' | 'RULE' | 'SYSTEM';
  actorName: string | null;
  command: string;
  succeeded: boolean;
}

export interface LightTimer {
  id: string;
  deviceId: string;
  creatorId: string;
  deadline: number;
  status: 'PENDING' | 'CLAIMED' | 'CANCELLED' | 'SUCCEEDED' | 'FAILED' | 'MISSED' | 'UNKNOWN';
}

export interface Room {
  id: string;
  name: string;
  floor: string | null;
  deviceIds: string[];
}

export interface RoomLayout {
  rooms: Room[] | null;
}

export type LightGroup = { roomId: string } | { floor: string };

export interface LightGroupOutcome {
  deviceId: string;
  name: string;
  ok: boolean;
  error?: string;
}

export interface Dashboard extends RoomLayout {
  householdId: string;
  devices: Device[];
  rules: AutomationRule[];
  lightTimers: LightTimer[] | null;
}

export interface DeviceRegistration {
  id: string;
  householdId: string;
  name: string;
  ipAddress: string;
  type: DeviceType;
  status?: DeviceStatus;
  attributes?: Record<string, unknown>;
  /** Driver configuration, e.g. `{ driver: 'hue', lightId: '3' }`. Omit for a simulated device. */
  metadata?: Record<string, unknown>;
}

/** GET /devices/discover entry: a registration candidate without a household. */
export type DiscoveredDevice = Omit<DeviceRegistration, 'householdId'>;

/** Frames pushed over /api/v1/ws. */
export type ServerEvent =
  | { type: 'snapshot'; payload: Dashboard }
  | { type: 'device_state'; device: Device }
  | { type: 'pong' };

export const isLight = (device: Device): device is Light => device.type === 'light';

export const isSpeaker = (device: Device): device is SmartSpeaker => device.type === 'speaker';
