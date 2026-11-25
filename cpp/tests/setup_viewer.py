#!/usr/bin/env python3
"""Create the viewer user (password 'admin', same hash as the seeded admin)
on a fresh AIMS SQLite DB, for the stage-1 comparison test's 403 cases.
Usage: python3 setup_viewer.py <db-path> [<db-path> ...]
"""
import sqlite3
import sys

SQL = [
    """INSERT INTO users (username, hashed_password, is_superuser, is_active,
                          must_change_password)
       SELECT 'viewer', hashed_password, 0, 1, 0 FROM users
       WHERE username = 'admin'""",
    """INSERT INTO user_roles (user_id, role_id)
       SELECT u.id, r.id FROM users u, roles r
       WHERE u.username = 'viewer' AND r.code = 'viewer'""",
]

for path in sys.argv[1:]:
    con = sqlite3.connect(path)
    try:
        for stmt in SQL:
            con.execute(stmt)
        con.commit()
        print(f"{path}: viewer created")
    finally:
        con.close()
