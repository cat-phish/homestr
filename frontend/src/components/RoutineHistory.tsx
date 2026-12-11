import type { AutomationRun, Device, RuleActionOutcome } from '@/types';
import { commandLabel } from '@/utils/commandLabel';

const statusLabels: Record<AutomationRun['status'], string> = {
  RUNNING: 'Running',
  SUCCEEDED: 'Succeeded',
  FAILED: 'Failed',
  TRUNCATED: 'Stopped at action limit',
  INCOMPLETE: 'Incomplete',
  SKIPPED: 'Skipped',
};

const triggerLabels: Record<AutomationRun['triggerType'], string> = {
  MANUAL: 'Manual',
  SCHEDULE: 'Scheduled',
  DEVICE_STATE: 'Device state',
};

interface ActionResultsProps {
  actions: RuleActionOutcome[];
  ruleId: string;
  devices: Device[];
}

export function RuleActionResults({ actions, ruleId, devices }: ActionResultsProps) {
  return (
    <ol>
      {actions.map((action, index) => (
        <li key={index}>
          {action.ruleId !== ruleId && `${action.ruleName} · `}
          {devices.find((device) => device.id === action.deviceId)?.name ?? action.deviceId}
          {' · '}
          {commandLabel(action.command)} · {action.succeeded ? 'Succeeded' : 'Failed'}
          {action.error && ` · ${action.error}`}
        </li>
      ))}
    </ol>
  );
}

interface RunDetailsProps {
  run: AutomationRun;
  devices: Device[];
  latest?: boolean;
}

function RunDetails({ run, devices, latest = false }: RunDetailsProps) {
  const time = new Date(run.startedAt * 1000);
  return (
    <details>
      <summary>
        {latest && 'Last run · '}
        {triggerLabels[run.triggerType]} · {statusLabels[run.status]} ·{' '}
        <time dateTime={time.toISOString()}>{time.toLocaleString()}</time>
      </summary>
      {run.status === 'SKIPPED' ? (
        <p>{run.skipReason ?? 'The run condition was not met.'}</p>
      ) : run.actions.length > 0 ? (
        <RuleActionResults actions={run.actions} ruleId={run.ruleId} devices={devices} />
      ) : (
        <p>
          {run.status === 'INCOMPLETE'
            ? 'The hub stopped before recording the results.'
            : run.status === 'RUNNING'
              ? 'Waiting for results. Delayed actions may still be waiting to run.'
              : 'No actions ran.'}
        </p>
      )}
    </details>
  );
}

interface Props {
  runs: AutomationRun[] | null | undefined;
  devices: Device[];
}

export function RoutineHistory({ runs, devices }: Props) {
  const [latest, ...earlier] = runs ?? [];
  return (
    <div className="routine-outcome">
      {latest ? (
        <RunDetails run={latest} devices={devices} latest />
      ) : (
        <small>Last run: {runs === null ? 'History unavailable' : 'No runs yet'}</small>
      )}
      {earlier.length > 0 && (
        <details>
          <summary>Earlier runs</summary>
          <ul>
            {earlier.map((run) => (
              <li key={run.id}>
                <RunDetails run={run} devices={devices} />
              </li>
            ))}
          </ul>
        </details>
      )}
    </div>
  );
}
