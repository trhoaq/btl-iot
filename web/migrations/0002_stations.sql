CREATE TABLE stations (
    node_id TEXT PRIMARY KEY NOT NULL,
    name TEXT,
    latitude REAL,
    longitude REAL,
    note TEXT NOT NULL DEFAULT '',
    last_received_at INTEGER
);

-- Each station appears at most once per batch, even if it sent multiple lines.
CREATE TABLE station_readings (
    node_id TEXT NOT NULL REFERENCES stations(node_id),
    reading_id INTEGER NOT NULL REFERENCES readings(row_id) ON DELETE CASCADE,
    uart TEXT NOT NULL,
    PRIMARY KEY (node_id, reading_id)
) WITHOUT ROWID;
CREATE INDEX station_readings_batch ON station_readings (reading_id);

-- Split literal newlines before parsing JSON. Plain text and malformed JSON
-- still appear in the unassigned UART stream (empty node_id).
CREATE VIEW station_frames AS
SELECT r.row_id, f.key AS ordinal, f.value AS line,
       CASE WHEN json_type(j.value, '$.node_id') = 'text'
            THEN trim(json_extract(j.value, '$.node_id')) ELSE '' END AS node_id,
       json_extract(j.value, '$.type') IS 'schema' AS is_schema,
       j.value AS payload
FROM readings AS r
JOIN json_each((
    WITH RECURSIVE lines(rest, line) AS (
        SELECT r.uart || char(10), ''
        UNION ALL
        SELECT substr(rest, instr(rest, char(10)) + 1),
               rtrim(substr(rest, 1, instr(rest, char(10)) - 1), char(13))
        FROM lines WHERE rest <> ''
    )
    SELECT json_group_array(line) FROM lines WHERE trim(line) <> ''
)) AS f
JOIN json_each(json_array(CASE WHEN json_valid(f.value) THEN f.value ELSE '{}' END)) AS j;

-- Share indexing between historical records and live inserts. A duplicate
-- MQTT envelope never fires the AFTER INSERT trigger on readings.
CREATE VIEW station_index_input AS SELECT row_id, received_at FROM readings WHERE 0;
CREATE TRIGGER index_station_batch INSTEAD OF INSERT ON station_index_input BEGIN
    INSERT INTO stations (node_id, last_received_at)
    SELECT node_id, NEW.received_at FROM station_frames
    WHERE row_id = NEW.row_id AND NOT is_schema
    GROUP BY node_id
    ON CONFLICT(node_id) DO UPDATE SET last_received_at =
        max(coalesce(stations.last_received_at, 0), excluded.last_received_at);

    INSERT INTO station_readings (node_id, reading_id, uart)
    SELECT node_id, NEW.row_id, group_concat(line, char(10) ORDER BY ordinal)
    FROM station_frames WHERE row_id = NEW.row_id AND NOT is_schema GROUP BY node_id;

    INSERT INTO stations (node_id, name, latitude, longitude, note)
    SELECT node_id, json_extract(payload, '$.name'), json_extract(payload, '$.latitude'),
           json_extract(payload, '$.longitude'), coalesce(json_extract(payload, '$.note'), '')
    FROM station_frames WHERE row_id = NEW.row_id AND is_schema AND node_id <> ''
      AND json_type(payload, '$.name') = 'text' AND trim(json_extract(payload, '$.name')) <> ''
      AND json_type(payload, '$.latitude') IN ('integer', 'real')
      AND json_type(payload, '$.longitude') IN ('integer', 'real')
      AND json_extract(payload, '$.latitude') BETWEEN -90 AND 90
      AND json_extract(payload, '$.longitude') BETWEEN -180 AND 180
      AND coalesce(json_type(payload, '$.note'), 'text') = 'text'
    ORDER BY ordinal
    ON CONFLICT(node_id) DO UPDATE SET name = excluded.name, latitude = excluded.latitude,
        longitude = excluded.longitude, note = excluded.note;
END;

CREATE TRIGGER index_new_reading AFTER INSERT ON readings BEGIN
    INSERT INTO station_index_input VALUES (NEW.row_id, NEW.received_at);
END;

INSERT INTO station_index_input
SELECT row_id, received_at FROM readings
WHERE received_at >= (unixepoch() - 86400) * 1000 ORDER BY row_id;
