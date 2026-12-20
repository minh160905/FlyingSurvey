PRAGMA foreign_keys = ON;
BEGIN IMMEDIATE;

CREATE TABLE IF NOT EXISTS accounts (
    id INTEGER PRIMARY KEY,
    username TEXT NOT NULL UNIQUE,
    password_hash TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS devices (
    id TEXT PRIMARY KEY NOT NULL,
    owner_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE RESTRICT
);
CREATE INDEX IF NOT EXISTS devices_by_owner ON devices(owner_id);

CREATE TABLE IF NOT EXISTS device_labels (
    device_id TEXT PRIMARY KEY NOT NULL REFERENCES devices(id) ON DELETE CASCADE,
    name TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS waypoints (
    device_id TEXT NOT NULL REFERENCES devices(id) ON DELETE RESTRICT,
    position INTEGER NOT NULL CHECK (typeof(position) = 'integer' AND position >= 1),
    latitude REAL NOT NULL CHECK (latitude BETWEEN -90 AND 90),
    longitude REAL NOT NULL CHECK (longitude BETWEEN -180 AND 180),
    PRIMARY KEY (device_id, position)
);

CREATE TABLE IF NOT EXISTS reports (
    id INTEGER PRIMARY KEY,
    device_id TEXT NOT NULL REFERENCES devices(id) ON DELETE RESTRICT,
    measured_at INTEGER NOT NULL CHECK (typeof(measured_at) = 'integer'),
    latitude REAL CHECK (latitude BETWEEN -90 AND 90),
    longitude REAL CHECK (longitude BETWEEN -180 AND 180),
    altitude_m REAL,
    speed_m_s REAL,
    temperature_c REAL,
    humidity_pct REAL,
    air_quality_index INTEGER,
    operating_state TEXT,
    battery_pct REAL,
    remaining_range_m REAL
);
CREATE INDEX IF NOT EXISTS reports_by_device_time ON reports(device_id, measured_at);
CREATE INDEX IF NOT EXISTS reports_by_device_id ON reports(device_id, id DESC);

COMMIT;
