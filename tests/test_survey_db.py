from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import unittest


SCHEMA = (Path(__file__).resolve().parents[1] / "db/schema.sql").read_text(
    encoding="utf-8"
)
ADD_WAYPOINT = """
    INSERT INTO waypoints(device_id, position, latitude, longitude)
    VALUES (?, ?, ?, ?)
"""


class SurveyDatabaseTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = Path(directory.name) / "survey.db"
        with closing(sqlite3.connect(self.path)) as db, db:
            db.executescript(SCHEMA)
            self.assertEqual(db.execute("PRAGMA foreign_keys").fetchone(), (1,))
            db.execute("INSERT INTO accounts VALUES (1, 'pilot', 'test-hash')")
            db.execute("INSERT INTO devices(id, owner_id) VALUES ('SIM-01', 1)")
            db.executemany(ADD_WAYPOINT, [
                ("SIM-01", 2, 21.02, 105.82),
                ("SIM-01", 1, 21.01, 105.81),
            ])
            db.execute("""
                INSERT INTO reports(device_id, measured_at, temperature_c)
                VALUES ('SIM-01', 1700000000, 23.5)
            """)

    def test_reopen_and_reapply_schema_preserves_data(self):
        with closing(sqlite3.connect(self.path)) as db:
            db.executescript(SCHEMA)
            rows = db.execute("""
                SELECT a.username, a.password_hash, d.id, r.measured_at, r.temperature_c
                FROM devices d JOIN accounts a ON a.id = d.owner_id
                JOIN reports r ON r.device_id = d.id
            """).fetchall()
            self.assertEqual(rows, [("pilot", "test-hash", "SIM-01", 1700000000, 23.5)])
            self.assertEqual(db.execute("""
                SELECT position, latitude, longitude FROM waypoints
                WHERE device_id = 'SIM-01' ORDER BY position
            """).fetchall(), [(1, 21.01, 105.81), (2, 21.02, 105.82)])

    def test_foreign_keys_on_reopened_connection(self):
        with closing(sqlite3.connect(self.path)) as db:
            db.execute("PRAGMA foreign_keys = ON")
            for sql in (
                "INSERT INTO devices(id, owner_id) VALUES ('SIM-02', 99)",
                "INSERT INTO waypoints VALUES ('missing', 1, 0, 0)",
                "INSERT INTO reports(device_id, measured_at) VALUES ('missing', 123)",
                "DELETE FROM accounts WHERE id = 1",
                "DELETE FROM devices WHERE id = 'SIM-01'",
            ):
                with self.subTest(sql=sql), self.assertRaises(sqlite3.IntegrityError):
                    db.execute(sql)
            self.assertEqual(db.execute("PRAGMA foreign_key_check").fetchall(), [])

    def test_waypoint_order_is_unique_per_device(self):
        with closing(sqlite3.connect(self.path)) as db:
            db.execute("PRAGMA foreign_keys = ON")
            db.execute("INSERT INTO devices(id, owner_id) VALUES ('SIM-02', 1)")
            db.execute(ADD_WAYPOINT, ("SIM-02", 1, 0, 0))
            for invalid_position in (1, 0, 1.5):
                with self.subTest(position=invalid_position), self.assertRaises(sqlite3.IntegrityError):
                    db.execute(ADD_WAYPOINT, ("SIM-01", invalid_position, 0, 0))

    def test_report_requires_measurement_time(self):
        with closing(sqlite3.connect(self.path)) as db:
            with self.assertRaises(sqlite3.IntegrityError):
                db.execute("INSERT INTO reports(device_id) VALUES ('SIM-01')")

    def test_username_is_unique(self):
        with closing(sqlite3.connect(self.path)) as db:
            with self.assertRaises(sqlite3.IntegrityError):
                db.execute("INSERT INTO accounts(username,password_hash) VALUES ('pilot','other-hash')")
            db.execute("INSERT INTO accounts(username,password_hash) VALUES ('surveyor','test-hash')")
            self.assertEqual(db.execute("SELECT username FROM accounts ORDER BY id").fetchall(),
                             [("pilot",), ("surveyor",)])
