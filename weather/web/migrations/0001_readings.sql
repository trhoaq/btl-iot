CREATE TABLE readings (
    row_id INTEGER PRIMARY KEY AUTOINCREMENT,
    batch_id TEXT NOT NULL UNIQUE,
    received_at INTEGER NOT NULL,
    uart TEXT NOT NULL
);

CREATE INDEX readings_received_at ON readings (received_at);
