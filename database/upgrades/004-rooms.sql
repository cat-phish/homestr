-- Apply to an existing database before starting the upgraded hub.
CREATE TABLE IF NOT EXISTS rooms (
    id           VARCHAR(36)  NOT NULL PRIMARY KEY,
    household_id VARCHAR(36)  NOT NULL,
    name         VARCHAR(100) NOT NULL,
    floor        VARCHAR(100) NULL,
    CONSTRAINT fk_rooms_household FOREIGN KEY (household_id)
        REFERENCES households (id) ON DELETE CASCADE
) ENGINE = InnoDB;

ALTER TABLE devices
    ADD COLUMN IF NOT EXISTS room_id VARCHAR(36) NULL,
    ADD CONSTRAINT fk_devices_room FOREIGN KEY IF NOT EXISTS (room_id)
        REFERENCES rooms (id) ON DELETE SET NULL;
