-- Apply to the existing HomeStr schema before restarting the upgraded hub.
CREATE TABLE IF NOT EXISTS light_timers (
    device_id    VARCHAR(36) NOT NULL PRIMARY KEY,
    household_id VARCHAR(36) NOT NULL,
    id           CHAR(32)    NOT NULL,
    creator_id   VARCHAR(36) NOT NULL,  -- retained if the creator is removed
    deadline     BIGINT      NOT NULL,  -- UTC epoch seconds
    status       ENUM('PENDING', 'CLAIMED', 'CANCELLED', 'SUCCEEDED', 'FAILED',
                      'MISSED', 'UNKNOWN') NOT NULL DEFAULT 'PENDING',
    CONSTRAINT fk_light_timers_device FOREIGN KEY (device_id)
        REFERENCES devices (id) ON DELETE CASCADE,
    CONSTRAINT fk_light_timers_household FOREIGN KEY (household_id)
        REFERENCES households (id) ON DELETE CASCADE,
    CONSTRAINT uq_light_timers_id UNIQUE (id),
    INDEX idx_light_timers_due (household_id, status, deadline)
) ENGINE = InnoDB;
