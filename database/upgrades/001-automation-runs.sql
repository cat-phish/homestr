-- Apply to the existing HomeStr schema before restarting the upgraded hub.
CREATE TABLE IF NOT EXISTS automation_runs (
    id              BIGINT       NOT NULL AUTO_INCREMENT PRIMARY KEY,
    household_id    VARCHAR(36)  NOT NULL,
    rule_id         VARCHAR(36)  NOT NULL,
    parent_run_id   BIGINT       NULL,  -- preserve the ID if the parent routine is deleted
    trigger_type    ENUM('SCHEDULE', 'DEVICE_STATE', 'MANUAL') NOT NULL,
    trigger_payload JSON         NOT NULL,
    started_at      BIGINT       NOT NULL,  -- UTC epoch seconds
    status          ENUM('RUNNING', 'SUCCEEDED', 'FAILED', 'TRUNCATED', 'INCOMPLETE') NOT NULL,
    actions         JSON         NOT NULL,
    CONSTRAINT fk_runs_household FOREIGN KEY (household_id)
        REFERENCES households (id) ON DELETE CASCADE,
    CONSTRAINT fk_runs_rule FOREIGN KEY (rule_id)
        REFERENCES automation_rules (id) ON DELETE CASCADE,
    INDEX idx_runs_recent (household_id, rule_id, id),
    INDEX idx_runs_status (household_id, status)
) ENGINE = InnoDB;
