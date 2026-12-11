-- Apply after 001-automation-runs.sql, before starting the upgraded hub.
ALTER TABLE automation_rules
    ADD COLUMN IF NOT EXISTS condition_payload JSON NULL;

ALTER TABLE automation_runs
    MODIFY COLUMN status
        ENUM('RUNNING', 'SUCCEEDED', 'FAILED', 'TRUNCATED', 'INCOMPLETE', 'SKIPPED') NOT NULL,
    ADD COLUMN IF NOT EXISTS skip_reason VARCHAR(255) NULL;
