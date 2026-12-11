-- Apply to an existing database before starting the upgraded hub.
ALTER TABLE automation_actions
    ADD COLUMN IF NOT EXISTS delay_seconds INT UNSIGNED NOT NULL DEFAULT 0,
    ADD CONSTRAINT IF NOT EXISTS ck_actions_delay CHECK (delay_seconds <= 3600);
