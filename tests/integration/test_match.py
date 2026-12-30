import os
import socket
import tempfile
import time
import unittest
from tests.integration.helpers import (
    ServerProcess, WireClient, login_many, play_until_result, pump_events
)

RECV_TIMEOUT_S = 3.0
SEAT_COUNT = 4
HEARTBEAT_MS = "500"
HEARTBEAT_CLOSE_WITHIN_S = 2.0
HEARTBEAT_ALIVE_FOR_S = 2.0
PING_INTERVAL_S = 0.2
QUIET_WINDOW_S = 0.5


def error_code(resp):
    if resp.get("type") != "ERROR":
        return None
    return resp.get("payload", {}).get("code")


def recv_game_state(client, predicate=lambda state: True, timeout=RECV_TIMEOUT_S):
    deadline = time.time() + timeout
    while True:
        remaining = deadline - time.time()
        if remaining <= 0:
            raise TimeoutError("Timed out waiting for matching GAME_STATE")
        state = client.recv_event("GAME_STATE", timeout=remaining)["payload"]
        if predicate(state):
            return state


def wait_for_eof(sock, timeout):
    """Return True once the peer closes the socket within timeout seconds."""
    deadline = time.time() + timeout
    while True:
        remaining = deadline - time.time()
        if remaining <= 0:
            return False
        sock.settimeout(remaining)
        try:
            if sock.recv(65536) == b"":
                return True
        except (ConnectionResetError, BrokenPipeError):
            return True
        except socket.timeout:
            return False


def start_classic_match(server):
    """Four humans in one classic room; returns (clients by seat, initial GAME_STATE per seat)."""
    members = login_many(server, SEAT_COUNT)
    host = members[0]
    clients = [host] + [None] * (SEAT_COUNT - 1)
    created = host.request("ROOM_CREATE", {"mode": "classic"})
    assert created["type"] == "OK", created
    code = created["payload"]["roomId"]
    host.room_code = code
    for client in members[1:]:
        joined = client.request("ROOM_JOIN", {"code": code})
        assert joined["type"] == "OK", joined
        # Guests get a random seat, so sort them by the seat the server picked.
        clients[joined["payload"]["seat"]] = client
    started = host.request("ROOM_START", {})
    assert started["type"] == "OK", started
    states = [recv_game_state(client) for client in clients]
    for client, state in zip(clients, states):
        client.game_state = state
    return clients, states


def close_all(clients):
    for client in clients:
        client.close()


class TestMatch(unittest.TestCase):
    def test_room_start_sends_private_views(self):
        with ServerProcess() as server:
            clients, states = start_classic_match(server)
            try:
                match_ids = {state["matchId"] for state in states}
                self.assertEqual(len(match_ids), 1)
                for seat, state in enumerate(states):
                    self.assertEqual(state["viewerSeat"], seat)
                    self.assertEqual(state["phase"], "PLAYING")
                    for player in state["players"]:
                        if player["seat"] == seat:
                            self.assertIn("hand", player)
                        else:
                            self.assertNotIn("hand", player)
            finally:
                close_all(clients)

    def test_play_ok_and_state(self):
        with ServerProcess() as server:
            clients, states = start_classic_match(server)
            try:
                turn = states[0]["turn"]
                actor = clients[turn]
                before = states[turn]
                req_id = actor.next_id
                actor.next_id += 1
                actor.send_envelope(req_id, "DRAW", {
                    "matchId": before["matchId"], "turnNo": before["turnNo"]
                })
                got_ok = False
                newer_state = None
                deadline = time.time() + RECV_TIMEOUT_S
                while not (got_ok and newer_state):
                    remaining = deadline - time.time()
                    self.assertGreater(remaining, 0, "missing OK or GAME_STATE after DRAW")
                    env = actor.recv_envelope(timeout=remaining)
                    if env.get("id") == req_id:
                        self.assertEqual(env["type"], "OK", env)
                        got_ok = True
                    elif env.get("type") == "GAME_STATE":
                        if env["payload"]["revision"] > before["revision"]:
                            newer_state = env["payload"]
                self.assertEqual(newer_state["viewerSeat"], turn)
            finally:
                close_all(clients)

    def test_full_match_reaches_result(self):
        with ServerProcess() as server:
            clients, states = start_classic_match(server)
            try:
                result = play_until_result(clients, timeout=60)
                self.assertIs(result["ranked"], False)
                self.assertEqual(len(result["players"]), SEAT_COUNT)
                self.assertEqual(result["matchId"], states[0]["matchId"])
                for client in clients:
                    env = client.recv_event("MATCH_RESULT")
                    self.assertEqual(env["payload"]["matchId"], result["matchId"])
            finally:
                close_all(clients)

    def test_match_log_file_per_match(self):
        with tempfile.TemporaryDirectory() as parent:
            log_dir = os.path.join(parent, "matches")
            with ServerProcess(extra_args=["--match-log", log_dir]) as server:
                clients, _ = start_classic_match(server)
                try:
                    result = play_until_result(clients, timeout=60)
                finally:
                    close_all(clients)
                clients, states = start_classic_match(server)
                leaver = clients[0].request("MATCH_LEAVE", {"matchId": states[0]["matchId"]})
                self.assertEqual(leaver["type"], "OK", leaver)
                close_all(clients)
                time.sleep(QUIET_WINDOW_S)
            logs = {}
            for name in os.listdir(log_dir):
                with open(os.path.join(log_dir, name), encoding="utf-8") as log_file:
                    logs[name] = log_file.read()
        self.assertEqual(set(logs), {result["matchId"] + ".txt", states[0]["matchId"] + ".txt"})
        finished = logs[result["matchId"] + ".txt"]
        self.assertIn("--- Lượt 1: ", finished)
        self.assertRegex(finished, r"\n\d\d:\d\d:\d\d .+ hết bài\n")
        self.assertEqual(finished.count(": THẮNG, còn 0 lá"), 1)
        left = logs[states[0]["matchId"] + ".txt"]
        self.assertEqual(left.count("rời trận, bị xử thua"), 1)
        self.assertEqual(left.count("Trận bị huỷ"), 1)

    def test_spoof_and_fake_opcodes(self):
        with ServerProcess() as server:
            clients, states = start_classic_match(server)
            stranger = WireClient("127.0.0.1", server.port)
            try:
                turn = states[0]["turn"]
                state = states[turn]
                hand = state["players"][turn]["hand"]
                # A well-formed PLAY (legal card, color for wilds) so that
                # BAD_REQUEST can only come from the spoofed "seat" field.
                legal = state["legalCardIds"]
                card = next((c for c in hand if legal and c["id"] == legal[0]), hand[0])
                play = {
                    "matchId": state["matchId"], "turnNo": state["turnNo"],
                    "cardId": card["id"], "seat": 0
                }
                if card["color"] == "wild":
                    play["color"] = "red"
                spoofed = clients[turn].request("PLAY", play)
                self.assertEqual(error_code(spoofed), "BAD_REQUEST", spoofed)
                for fake in ("TIMEOUT", "UNO_PENALTY"):
                    resp = clients[turn].request(fake, {})
                    self.assertEqual(error_code(resp), "BAD_REQUEST", resp)
                anonymous = stranger.request("DRAW", {
                    "matchId": state["matchId"], "turnNo": state["turnNo"]
                })
                self.assertEqual(error_code(anonymous), "UNAUTHENTICATED", anonymous)
            finally:
                stranger.close()
                close_all(clients)

    def test_resume_reclaims_seat(self):
        with ServerProcess() as server:
            clients, _ = start_classic_match(server)
            replacement = None
            try:
                token = clients[2].token
                clients[2].close()
                for seat in (0, 1, 3):
                    recv_game_state(
                        clients[seat], lambda state: state["players"][2]["connected"] is False)
                replacement = WireClient("127.0.0.1", server.port)
                resumed = replacement.request("RESUME", {"token": token})
                self.assertEqual(resumed["type"], "OK", resumed)
                self.assertNotIn("token", resumed["payload"])
                state = recv_game_state(replacement)
                self.assertEqual(state["viewerSeat"], 2)
                self.assertIn("hand", state["players"][2])
            finally:
                if replacement:
                    replacement.close()
                close_all(clients)

    def test_relogin_keeps_seat(self):
        with ServerProcess() as server:
            clients, _ = start_classic_match(server)
            fresh = WireClient("127.0.0.1", server.port)
            try:
                old = clients[1]
                logged_in = fresh.request("LOGIN", {"email": old.email, "password": old.password})
                self.assertEqual(logged_in["type"], "OK", logged_in)
                self.assertTrue(wait_for_eof(old.sock, RECV_TIMEOUT_S),
                                "old socket should be closed by relogin")
                state = recv_game_state(fresh)
                self.assertEqual(state["viewerSeat"], 1)
                time.sleep(QUIET_WINDOW_S)
                for seat in (0, 2, 3):
                    pump_events(clients[seat])
                    types = [env.get("type") for env in clients[seat]._queue]
                    self.assertNotIn("MATCH_RESULT", types)
            finally:
                fresh.close()
                close_all(clients)

    def test_relogin_single_human_keeps_match(self):
        with ServerProcess() as server:
            human = login_many(server, 1)[0]
            fresh = WireClient("127.0.0.1", server.port)
            try:
                created = human.request("ROOM_CREATE", {"mode": "classic"})
                self.assertEqual(created["type"], "OK", created)
                seat = created["payload"]["seat"]
                for bot_seat in range(SEAT_COUNT):
                    if bot_seat == seat:
                        continue
                    added = human.request("ROOM_BOT", {"seat": bot_seat, "level": "easy"})
                    self.assertEqual(added["type"], "OK", added)
                started = human.request("ROOM_START", {})
                self.assertEqual(started["type"], "OK", started)
                match_id = recv_game_state(human)["matchId"]

                logged_in = fresh.request("LOGIN", {
                    "email": human.email, "password": human.password
                })
                self.assertEqual(logged_in["type"], "OK", logged_in)
                self.assertTrue(wait_for_eof(human.sock, RECV_TIMEOUT_S),
                                "old socket should be closed by relogin")
                state = recv_game_state(fresh)
                self.assertEqual(state["matchId"], match_id)
                self.assertEqual(state["viewerSeat"], seat)
                self.assertIs(state["players"][seat]["connected"], True)
                time.sleep(QUIET_WINDOW_S)
                pump_events(fresh)
                types = [env.get("type") for env in fresh._queue]
                self.assertNotIn("MATCH_RESULT", types)
                # The seat is still ours: a match command is accepted, not NOT_FOUND.
                chat = fresh.request("CHAT", {"matchId": match_id, "chatId": 0})
                self.assertEqual(chat["type"], "OK", chat)
            finally:
                fresh.close()
                human.close()

    def test_relogin_keeps_waiting_room(self):
        with ServerProcess() as server:
            host, guest = login_many(server, 2)
            fresh = WireClient("127.0.0.1", server.port)
            try:
                created = host.request("ROOM_CREATE", {"mode": "classic"})
                self.assertEqual(created["type"], "OK", created)
                joined = guest.request("ROOM_JOIN", {"code": created["payload"]["roomId"]})
                self.assertEqual(joined["type"], "OK", joined)
                logged_in = fresh.request("LOGIN", {
                    "email": guest.email, "password": guest.password
                })
                self.assertEqual(logged_in["type"], "OK", logged_in)
                self.assertTrue(wait_for_eof(guest.sock, RECV_TIMEOUT_S))
                # Still a member, so creating another room is refused.
                again = fresh.request("ROOM_CREATE", {"mode": "classic"})
                self.assertEqual(error_code(again), "BUSY", again)
            finally:
                fresh.close()
                close_all([host, guest])

    def test_heartbeat_timeout(self):
        extra = ["--heartbeat-ms", HEARTBEAT_MS]
        with ServerProcess(extra_args=extra) as server:
            with WireClient("127.0.0.1", server.port) as silent:
                self.assertTrue(wait_for_eof(silent.sock, HEARTBEAT_CLOSE_WITHIN_S),
                                "silent client should be closed by heartbeat")
            with WireClient("127.0.0.1", server.port) as chatty:
                deadline = time.time() + HEARTBEAT_ALIVE_FOR_S
                while time.time() < deadline:
                    resp = chatty.request("PING", {})
                    self.assertEqual(resp["type"], "OK", resp)
                    time.sleep(PING_INTERVAL_S)
                resp = chatty.request("PING", {})
                self.assertEqual(resp["type"], "OK", resp)

    def test_leave_forfeits_and_frees_player(self):
        with ServerProcess() as server:
            clients, states = start_classic_match(server)
            try:
                left = clients[0].request("MATCH_LEAVE", {"matchId": states[0]["matchId"]})
                self.assertEqual(left["type"], "OK", left)
                self.assertEqual(left["payload"]["elo"], clients[0].me["elo"], left)
                # The others see a bot holding the account's seat.
                recv_game_state(clients[1], lambda state: state["players"][0]["isBot"]
                                and state["players"][0]["userId"] == clients[0].me["userId"])
                again = clients[0].request("MATCH_LEAVE", {"matchId": states[0]["matchId"]})
                self.assertEqual(error_code(again), "NOT_FOUND", again)
                # The vacated seat must not let anyone into a room that is mid-match.
                rejoined = clients[0].request("ROOM_JOIN", {"code": clients[0].room_code})
                self.assertEqual(error_code(rejoined), "ROOM_FULL", rejoined)
                created = clients[0].request("ROOM_CREATE", {"mode": "classic"})
                self.assertEqual(created["type"], "OK", created)
            finally:
                close_all(clients)

    def test_last_player_wins_when_everyone_leaves(self):
        with ServerProcess() as server:
            clients, states = start_classic_match(server)
            try:
                match_id = states[0]["matchId"]
                for client in clients[1:]:
                    left = client.request("MATCH_LEAVE", {"matchId": match_id})
                    self.assertEqual(left["type"], "OK", left)
                result = clients[0].recv_event("MATCH_RESULT")["payload"]
                self.assertEqual(result["matchId"], match_id)
                self.assertEqual(result["winnerSeat"], 0)
                created = clients[0].request("ROOM_CREATE", {"mode": "classic"})
                self.assertEqual(created["type"], "OK", created)
            finally:
                close_all(clients)


if __name__ == "__main__":
    unittest.main()
