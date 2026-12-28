import json
import os
import sqlite3
import struct
import tempfile
import threading
import time
import unittest
from tests.integration.helpers import ServerProcess, WireClient

# A replaced connection must reach EOF well within this; a timeout fails the test.
PUSH_DRAIN_TIMEOUT_S = 2.0

def is_error(resp, expected_code):
    if resp.get("type") == expected_code:
        return True
    if resp.get("type") == "ERROR" and resp.get("payload", {}).get("code") == expected_code:
        return True
    return False

class TestAuth(unittest.TestCase):
    def test_log_shows_activity_without_secrets(self):
        with ServerProcess(extra_args=["--log"]) as server:
            client = WireClient("127.0.0.1", server.port)
            client.request("REGISTER", {"email": "log@example.com", "password": "Secret-Pass1",
                                        "name": "Logger", "avatar": "fox"})
            login = client.request("LOGIN", {"email": "log@example.com",
                                             "password": "Secret-Pass1"})
            client.close()
            server.proc.terminate()
            log = server.proc.stdout.read()
        for text in ("[CONN ] #0", "[RECV ] #0 LOGIN", "[SEND ] #0 OK", "[AUTH ] #0"):
            self.assertIn(text, log)
        self.assertNotIn("Secret-Pass1", log)
        self.assertNotIn(login["payload"]["token"], log)

    def test_register_and_login_flow(self):
        with ServerProcess() as server:
            with WireClient("127.0.0.1", server.port) as client:
                # 1. Register a new user
                reg_payload = {
                    "email": "alice@example.com",
                    "password": "secretpassword123",
                    "name": "Alice",
                    "avatar": "fox"
                }
                for invalid_name in ("", "   ", "12345678901234567"):
                    invalid = client.request("REGISTER", dict(reg_payload, name=invalid_name))
                    self.assertTrue(is_error(invalid, "BAD_REQUEST"), invalid)
                resp_reg = client.request("REGISTER", reg_payload)
                self.assertEqual(resp_reg["type"], "OK")
                duplicate = client.request("REGISTER", dict(reg_payload, name="Other"))
                self.assertTrue(is_error(duplicate, "EMAIL_TAKEN"), duplicate)

                # 2. Login with correct password
                login_payload = {
                    "email": "alice@example.com",
                    "password": "secretpassword123"
                }
                resp_login = client.request("LOGIN", login_payload)
                self.assertEqual(resp_login["type"], "OK")
                self.assertIn("token", resp_login["payload"])
                token = resp_login["payload"]["token"]
                self.assertEqual(len(token), 64)

                self.assertIn("me", resp_login["payload"])
                me = resp_login["payload"]["me"]
                self.assertEqual(me["name"], "Alice")
                self.assertEqual(me["avatar"], "fox")
                self.assertEqual(me["elo"], 1000)
                self.assertTrue("tag" in me or "userId" in me)
                if "tag" in me:
                    self.assertTrue(me["tag"].startswith("UNO#"))

                # 3. Login with wrong password returns UNAUTHENTICATED
                bad_login = {
                    "email": "alice@example.com",
                    "password": "wrongpassword999"
                }
                resp_bad = client.request("LOGIN", bad_login)
                self.assertTrue(is_error(resp_bad, "UNAUTHENTICATED"), f"Expected UNAUTHENTICATED, got {resp_bad}")

    def test_auth_worker_nonblocking(self):
        # Ensure that slow/heavy auth operations on Client A do NOT block PING on Client B
        with ServerProcess() as server:
            # Client A will request register/login
            client_a = WireClient("127.0.0.1", server.port)
            client_b = WireClient("127.0.0.1", server.port)
            try:
                # Register an account first
                resp_reg = client_a.request("REGISTER", {
                    "email": "speed@example.com",
                    "password": "heavy_password_12345",
                    "name": "Speedy",
                    "avatar": "panda"
                })
                self.assertEqual(resp_reg["type"], "OK")

                # Send LOGIN on Client A asynchronously
                client_a.send_envelope(999, "LOGIN", {
                    "email": "speed@example.com",
                    "password": "heavy_password_12345"
                })

                # Immediately send PING on Client B and measure round-trip time
                t0 = time.time()
                resp_ping = client_b.request("PING", {}, timeout=0.5)
                elapsed = time.time() - t0

                self.assertEqual(resp_ping["type"], "OK")
                self.assertLess(elapsed, 0.5, f"PING took too long ({elapsed:.3f}s), worker blocked event loop!")

                # Eventually Client A gets LOGIN response
                resp_login = client_a.recv_envelope(timeout=3.0)
                self.assertEqual(resp_login["type"], "OK")
            finally:
                client_a.close()
                client_b.close()

    def test_fd_reuse_after_disconnect(self):
        # Client disconnects right after submitting LOGIN. Slot is reassigned with new generation.
        # Server must safely drop the auth result without assigning session to new connection.
        with ServerProcess() as server:
            # Register user
            with WireClient("127.0.0.1", server.port) as reg_client:
                resp = reg_client.request("REGISTER", {
                    "email": "reuse@example.com",
                    "password": "password123",
                    "name": "Reuse",
                    "avatar": "owl"
                })
                self.assertEqual(resp["type"], "OK")

            # Client 1 connects, sends LOGIN, and IMMEDIATELY closes connection
            c1 = WireClient("127.0.0.1", server.port)
            c1.send_envelope(1, "LOGIN", {
                "email": "reuse@example.com",
                "password": "password123"
            })
            c1.close()

            # Client 2 connects immediately (likely grabbing the same slot, but new generation)
            c2 = WireClient("127.0.0.1", server.port)
            try:
                # Send PING on Client 2
                resp = c2.request("PING", {})
                self.assertEqual(resp["type"], "OK")

                # Wait a bit for auth worker to complete its job
                time.sleep(0.3)

                # Client 2 sends another PING - should work smoothly without interference
                resp2 = c2.request("PING", {})
                self.assertEqual(resp2["type"], "OK")
            finally:
                c2.close()

    def test_new_login_disconnects_old_connection(self):
        with ServerProcess() as server:
            # Register user
            with WireClient("127.0.0.1", server.port) as reg_client:
                resp = reg_client.request("REGISTER", {
                    "email": "multilogin@example.com",
                    "password": "password123",
                    "name": "Multi",
                    "avatar": "fox"
                })
                self.assertEqual(resp["type"], "OK")

            # Client A connects and logs in
            client_a = WireClient("127.0.0.1", server.port)
            resp_a = client_a.request("LOGIN", {
                "email": "multilogin@example.com",
                "password": "password123"
            })
            self.assertEqual(resp_a["type"], "OK")
            self.assertIn("token", resp_a["payload"])

            # Client B connects and logs in with the same account
            client_b = WireClient("127.0.0.1", server.port)
            resp_b = client_b.request("LOGIN", {
                "email": "multilogin@example.com",
                "password": "password123"
            })
            self.assertEqual(resp_b["type"], "OK")
            self.assertIn("token", resp_b["payload"])

            # Client A socket should be closed by server (reads EOF). Pushes
            # sent to A after its own LOGIN (e.g. FRIEND_STATE) may still be
            # buffered ahead of the EOF, so skip whole frames until it arrives.
            time.sleep(0.1)
            try:
                while True:
                    env = client_a.recv_envelope(timeout=PUSH_DRAIN_TIMEOUT_S)
                    self.assertEqual(env.get("id"), 0,
                                     f"Expected only pushes before EOF, got {env}")
            except (ConnectionResetError, BrokenPipeError):
                pass
            finally:
                client_a.close()
                client_b.close()

    def test_register_db_error_reports_storage_error(self):
        with tempfile.NamedTemporaryFile(suffix=".db", delete=False) as tmp:
            db_path = tmp.name

        try:
            with ServerProcess(db=db_path) as server:
                # Open sqlite connection to the db and lock it exclusively
                db_conn = sqlite3.connect(db_path, timeout=0.1)
                try:
                    db_conn.execute("BEGIN EXCLUSIVE")
                    with WireClient("127.0.0.1", server.port) as client:
                        resp = client.request("REGISTER", {
                            "email": "dberror@example.com",
                            "password": "password123",
                            "name": "DbError",
                            "avatar": "fox"
                        }, timeout=3.0)
                        self.assertEqual(resp["type"], "ERROR")
                        self.assertEqual(resp.get("payload", {}).get("code"), "STORAGE_ERROR")
                finally:
                    db_conn.rollback()
                    db_conn.close()
        finally:
            if os.path.exists(db_path):
                try:
                    os.remove(db_path)
                except OSError:
                    pass

if __name__ == "__main__":
    unittest.main()
