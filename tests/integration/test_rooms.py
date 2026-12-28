import json
import time
import unittest
from tests.integration.helpers import (
    ServerProcess, WireClient, login_many, play_until_result
)

SEAT_COUNT = 4
MATCH_TIMEOUT_S = 60
PUSH_TIMEOUT_S = 3.0

def is_error(resp, expected_code):
    if resp.get("type") == expected_code:
        return True
    if resp.get("type") == "ERROR" and resp.get("payload", {}).get("code") == expected_code:
        return True
    return False

def recv_until_type(client, expected_type, timeout=3.0):
    start = time.time()
    while time.time() - start < timeout:
        env = client.recv_envelope(timeout=timeout)
        if env.get("type") == expected_type:
            return env
    raise TimeoutError(f"Timed out waiting for {expected_type}")

def recv_until(client, expected_type, predicate, timeout=PUSH_TIMEOUT_S):
    """Skip pushes of expected_type until one satisfies predicate."""
    deadline = time.time() + timeout
    while True:
        remaining = deadline - time.time()
        if remaining <= 0:
            raise TimeoutError(f"Timed out waiting for matching {expected_type}")
        env = client.recv_event(expected_type, timeout=remaining)
        if predicate(env["payload"]):
            return env

def seat_user_ids(room_state):
    return [seat["userId"] for seat in room_state["seats"]
            if seat is not None and not seat["isBot"]]

def register_and_login(server, email, name, avatar):
    client = WireClient("127.0.0.1", server.port)
    client.request("REGISTER", {
        "email": email,
        "password": "password123",
        "name": name,
        "avatar": avatar
    })
    resp = client.request("LOGIN", {
        "email": email,
        "password": "password123"
    })
    user_id = resp["payload"]["me"]["userId"]
    return client, user_id

class TestRooms(unittest.TestCase):
    def test_room_creation_and_join_broadcast(self):
        with ServerProcess() as server:
            client_a, uid_a = register_and_login(server, "alice@test.com", "Alice", "fox")
            client_b, uid_b = register_and_login(server, "bob@test.com", "Bob", "bear")
            try:
                # Alice creates room
                resp_create = client_a.request("ROOM_CREATE", {"mode": "classic"})
                self.assertEqual(resp_create["type"], "OK")
                room_code = resp_create["payload"].get("code") or resp_create["payload"].get("roomId")
                self.assertIsNotNone(room_code)
                self.assertEqual(len(room_code), 6)

                # Alice gets push ROOM_STATE (id: 0)
                state_a1 = recv_until_type(client_a, "ROOM_STATE")
                self.assertEqual(state_a1["id"], 0)
                payload_a1 = state_a1["payload"]
                self.assertGreaterEqual(payload_a1["revision"], 1)
                self.assertEqual(payload_a1["hostSeat"], 0)
                self.assertEqual(len(payload_a1["seats"]), 4)

                # Check privacy: no email, token, password, or hash leaked
                raw_json = json.dumps(state_a1)
                self.assertNotIn("alice@test.com", raw_json)
                self.assertNotIn("password", raw_json)
                self.assertNotIn("hash", raw_json)
                self.assertNotIn("token", raw_json)

                # Bob joins room by code
                resp_join = client_b.request("ROOM_JOIN", {"code": room_code})
                self.assertEqual(resp_join["type"], "OK")
                seat_b = resp_join["payload"]["seat"]
                self.assertIn(seat_b, (1, 2, 3))

                # Both Alice and Bob receive push ROOM_STATE with updated revision
                state_a2 = recv_until_type(client_a, "ROOM_STATE")
                state_b2 = recv_until_type(client_b, "ROOM_STATE")

                self.assertGreater(state_a2["payload"]["revision"], payload_a1["revision"])
                self.assertEqual(state_a2["payload"]["revision"], state_b2["payload"]["revision"])

                # Check seats in broadcast
                seats = state_b2["payload"]["seats"]
                self.assertIsNotNone(seats[0])
                self.assertEqual(seats[0]["userId"], uid_a)
                self.assertEqual(seats[seat_b]["userId"], uid_b)
                self.assertEqual(sum(seat is None for seat in seats), 2)

                # Check privacy again
                raw_b = json.dumps(state_b2)
                self.assertNotIn("bob@test.com", raw_b)
                self.assertNotIn("alice@test.com", raw_b)
                self.assertNotIn("token", raw_b)
            finally:
                client_a.close()
                client_b.close()

    def test_host_privileges_and_bots(self):
        with ServerProcess() as server:
            client_a, uid_a = register_and_login(server, "host@test.com", "HostUser", "fox")
            client_b, uid_b = register_and_login(server, "guest@test.com", "GuestUser", "bear")
            try:
                resp_create = client_a.request("ROOM_CREATE", {"mode": "classic"})
                room_code = resp_create["payload"].get("code") or resp_create["payload"].get("roomId")
                seat_b = client_b.request("ROOM_JOIN", {"code": room_code})["payload"]["seat"]
                bot_seat = 2 if seat_b != 2 else 3

                # Drain join broadcast on client_a
                recv_until_type(client_a, "ROOM_STATE")

                # Guest attempts host actions -> FORBIDDEN
                resp_mode = client_b.request("ROOM_MODE", {"mode": "draft"})
                self.assertTrue(is_error(resp_mode, "FORBIDDEN"), f"Expected FORBIDDEN, got {resp_mode}")

                resp_bot = client_b.request("ROOM_BOT", {"seat": bot_seat, "level": "easy"})
                self.assertTrue(is_error(resp_bot, "FORBIDDEN"), f"Expected FORBIDDEN, got {resp_bot}")

                resp_kick = client_b.request("ROOM_KICK", {"seat": 0})
                self.assertTrue(is_error(resp_kick, "FORBIDDEN"), f"Expected FORBIDDEN, got {resp_kick}")

                # Host configures bot
                resp_host_bot = client_a.request("ROOM_BOT", {"seat": bot_seat, "level": "hard"})
                self.assertEqual(resp_host_bot["type"], "OK")

                # Both receive updated ROOM_STATE with the bot
                while True:
                    state_a = recv_until_type(client_a, "ROOM_STATE")
                    if state_a["payload"]["seats"][bot_seat] is not None:
                        break
                seats = state_a["payload"]["seats"]
                self.assertTrue(seats[bot_seat]["isBot"])
                self.assertEqual(seats[bot_seat]["botLevel"].lower(), "hard")
            finally:
                client_a.close()
                client_b.close()

    def test_invite_flow(self):
        with ServerProcess() as server:
            client_a, uid_a = register_and_login(server, "inviter@test.com", "Inviter", "fox")
            client_b, uid_b = register_and_login(server, "invitee@test.com", "Invitee", "owl")
            try:
                resp_create = client_a.request("ROOM_CREATE", {"mode": "classic"})
                room_code = resp_create["payload"].get("code") or resp_create["payload"].get("roomId")

                # Drain initial push on client A
                recv_until_type(client_a, "ROOM_STATE")

                # Alice sends invite to Bob
                resp_inv = client_a.request("INVITE_SEND", {"userId": uid_b, "kind": "room"})
                self.assertEqual(resp_inv["type"], "OK")
                invite_id = resp_inv["payload"].get("inviteId")
                self.assertIsNotNone(invite_id)

                # Bob receives push INVITE
                push_inv = recv_until_type(client_b, "INVITE")
                self.assertEqual(push_inv["payload"]["inviteId"], invite_id)
                self.assertEqual(push_inv["payload"]["kind"], "room")

                # Bob accepts invite
                resp_reply = client_b.request("INVITE_REPLY", {"inviteId": invite_id, "accept": True})
                self.assertEqual(resp_reply["type"], "OK")
                seat_b = resp_reply["payload"]["seat"]

                # Both receive push ROOM_STATE showing Bob in room
                state_a = recv_until_type(client_a, "ROOM_STATE")
                state_b = recv_until_type(client_b, "ROOM_STATE")
                self.assertEqual(state_a["payload"]["seats"][seat_b]["userId"], uid_b)
                self.assertEqual(state_b["payload"]["seats"][seat_b]["userId"], uid_b)
            finally:
                client_a.close()
                client_b.close()

    def test_party_limits(self):
        with ServerProcess() as server:
            client_a, uid_a = register_and_login(server, "p1@test.com", "Party1", "fox")
            client_b, uid_b = register_and_login(server, "p2@test.com", "Party2", "bear")
            client_c, uid_c = register_and_login(server, "p3@test.com", "Party3", "cat")
            try:
                # A opens a team room and invites B
                client_a.request("PARTY_CREATE", {"mode": "2v2"})
                client_a.recv_event("PARTY_STATE", timeout=PUSH_TIMEOUT_S)
                resp_inv = client_a.request("INVITE_SEND", {"userId": uid_b, "kind": "party", "mode": "2v2"})
                self.assertEqual(resp_inv["type"], "OK")
                inv_id = resp_inv["payload"]["inviteId"]

                push_inv = recv_until_type(client_b, "INVITE")
                self.assertEqual(push_inv["payload"]["inviteId"], inv_id)

                # B accepts
                resp_reply = client_b.request("INVITE_REPLY", {"inviteId": inv_id, "accept": True})
                self.assertEqual(resp_reply["type"], "OK")

                # Both receive PARTY_STATE
                pstate_a = recv_until_type(client_a, "PARTY_STATE")
                self.assertEqual(len(pstate_a["payload"]["members"]), 2)

                # Party is now full (max 2 members). Attempting to invite C to party fails
                resp_inv_c = client_a.request("INVITE_SEND", {"userId": uid_c, "kind": "party", "mode": "2v2"})
                self.assertTrue(is_error(resp_inv_c, "BUSY") or is_error(resp_inv_c, "ROOM_FULL") or is_error(resp_inv_c, "INVALID_ACTION"))

                # Party leave
                resp_leave = client_b.request("PARTY_LEAVE", {})
                self.assertEqual(resp_leave["type"], "OK")
            finally:
                client_a.close()
                client_b.close()
                client_c.close()

    def test_race_for_last_seat(self):
        with ServerProcess() as server:
            host, uid_h = register_and_login(server, "host_race@test.com", "HostRace", "fox")
            c1, uid_1 = register_and_login(server, "joiner1@test.com", "Joiner1", "bear")
            c2, uid_2 = register_and_login(server, "joiner2@test.com", "Joiner2", "cat")
            try:
                # Host creates room
                resp = host.request("ROOM_CREATE", {"mode": "classic"})
                self.assertEqual(resp["type"], "OK")
                code = resp["payload"].get("code") or resp["payload"].get("roomId")

                # Host fills seat 1 and seat 2 with bots
                resp_b1 = host.request("ROOM_BOT", {"seat": 1, "level": "easy"})
                self.assertEqual(resp_b1["type"], "OK")
                resp_b2 = host.request("ROOM_BOT", {"seat": 2, "level": "normal"})
                self.assertEqual(resp_b2["type"], "OK")

                # Room now has 3 players: seat 0 (host), seat 1 (bot), seat 2 (bot).
                # Exactly 1 empty seat remains (seat 3).
                import concurrent.futures
                def do_join(c):
                    return c.request("ROOM_JOIN", {"code": code})

                with concurrent.futures.ThreadPoolExecutor(max_workers=2) as executor:
                    f1 = executor.submit(do_join, c1)
                    f2 = executor.submit(do_join, c2)
                    r1 = f1.result()
                    r2 = f2.result()

                results = [r1, r2]
                ok_count = sum(1 for r in results if r.get("type") == "OK")
                full_count = sum(1 for r in results if is_error(r, "ROOM_FULL"))

                self.assertEqual(ok_count, 1, f"Expected exactly 1 OK, got {results}")
                self.assertEqual(full_count, 1, f"Expected exactly 1 ROOM_FULL, got {results}")

                ok_resp = next(r for r in results if r.get("type") == "OK")
                self.assertEqual(ok_resp["payload"]["seat"], 3)
            finally:
                host.close()
                c1.close()
                c2.close()

    def test_party_leave_broadcast(self):
        with ServerProcess() as server:
            client_a, uid_a = register_and_login(server, "pa@test.com", "PartyA", "fox")
            client_b, uid_b = register_and_login(server, "pb@test.com", "PartyB", "bear")
            try:
                # A opens a team room and invites B
                client_a.request("PARTY_CREATE", {"mode": "2v2"})
                client_a.recv_event("PARTY_STATE", timeout=PUSH_TIMEOUT_S)
                resp_inv = client_a.request("INVITE_SEND", {"userId": uid_b, "kind": "party", "mode": "2v2"})
                self.assertEqual(resp_inv["type"], "OK")
                inv_id = resp_inv["payload"]["inviteId"]

                push_inv = recv_until_type(client_b, "INVITE")
                self.assertEqual(push_inv["payload"]["inviteId"], inv_id)

                # B accepts
                resp_reply = client_b.request("INVITE_REPLY", {"inviteId": inv_id, "accept": True})
                self.assertEqual(resp_reply["type"], "OK")

                # Both receive PARTY_STATE with 2 members
                pstate_a = recv_until_type(client_a, "PARTY_STATE")
                pstate_b = recv_until_type(client_b, "PARTY_STATE")
                self.assertEqual(len(pstate_a["payload"]["members"]), 2)
                self.assertEqual(len(pstate_b["payload"]["members"]), 2)

                # B leaves party
                resp_leave = client_b.request("PARTY_LEAVE", {})
                self.assertEqual(resp_leave["type"], "OK")

                # The leaver gets an empty party, the other one keeps the party and its code
                pstate_leave_a = recv_until_type(client_a, "PARTY_STATE")
                pstate_leave_b = recv_until_type(client_b, "PARTY_STATE")
                self.assertEqual([member["userId"] for member in
                                  pstate_leave_a["payload"]["members"]], [uid_a])
                self.assertEqual(pstate_leave_a["payload"]["code"], pstate_a["payload"]["code"])
                self.assertEqual(len(pstate_leave_b["payload"]["members"]), 0)
            finally:
                client_a.close()
                client_b.close()

    def test_kick_notifies_target(self):
        with ServerProcess() as server:
            host, uid_h = register_and_login(server, "kickhost@test.com", "KickHost", "fox")
            guest, uid_g = register_and_login(server, "kicked@test.com", "Kicked", "bear")
            try:
                created = host.request("ROOM_CREATE", {"mode": "classic"})
                self.assertEqual(created["type"], "OK")
                joined = guest.request("ROOM_JOIN", {"code": created["payload"]["roomId"]})
                kicked_seat = joined["payload"]["seat"]

                kicked = host.request("ROOM_KICK", {"seat": kicked_seat})
                self.assertEqual(kicked["type"], "OK")

                state = recv_until(guest, "ROOM_STATE",
                                   lambda room: room["seats"][kicked_seat] is None)
                self.assertNotIn(uid_g, seat_user_ids(state["payload"]))
                self.assertEqual(seat_user_ids(state["payload"]), [uid_h])
                recv_until_type(guest, "KICKED")
            finally:
                host.close()
                guest.close()

    def test_party_invite_keeps_mode(self):
        with ServerProcess() as server:
            client_a, uid_a = register_and_login(server, "sidea@test.com", "SideA", "fox")
            client_b, uid_b = register_and_login(server, "sideb@test.com", "SideB", "bear")
            client_c, uid_c = register_and_login(server, "sidec@test.com", "SideC", "cat")
            try:
                missing = client_a.request("INVITE_SEND", {"userId": uid_c, "kind": "party"})
                self.assertTrue(is_error(missing, "BAD_REQUEST"), missing)
                unknown = client_a.request("INVITE_SEND",
                                           {"userId": uid_c, "kind": "party", "mode": "draft"})
                self.assertTrue(is_error(unknown, "BAD_REQUEST"), unknown)

                outside = client_a.request("INVITE_SEND",
                                           {"userId": uid_b, "kind": "party", "mode": "side"})
                self.assertTrue(is_error(outside, "INVALID_ACTION"), outside)
                client_a.request("PARTY_CREATE", {"mode": "side"})
                client_a.recv_event("PARTY_STATE", timeout=PUSH_TIMEOUT_S)
                sent = client_a.request("INVITE_SEND",
                                        {"userId": uid_b, "kind": "party", "mode": "side"})
                self.assertEqual(sent["type"], "OK")
                invite = recv_until_type(client_b, "INVITE")
                self.assertEqual(invite["payload"]["mode"], "side")

                reply = client_b.request("INVITE_REPLY",
                                         {"inviteId": invite["payload"]["inviteId"],
                                          "accept": True})
                self.assertEqual(reply["type"], "OK")
                for client in (client_a, client_b):
                    party = client.recv_event("PARTY_STATE", timeout=PUSH_TIMEOUT_S)
                    self.assertEqual(party["payload"]["mode"], "side")
                    self.assertEqual(len(party["payload"]["members"]), 2)
            finally:
                client_a.close()
                client_b.close()
                client_c.close()

    def test_room_closed_after_match(self):
        with ServerProcess() as server:
            clients = login_many(server, SEAT_COUNT)
            host, guest = clients[0], clients[1]
            try:
                created = host.request("ROOM_CREATE", {"mode": "classic"})
                self.assertEqual(created["type"], "OK")
                for client in clients[1:]:
                    joined = client.request("ROOM_JOIN", {"code": created["payload"]["roomId"]})
                    self.assertEqual(joined["type"], "OK")
                started = host.request("ROOM_START", {})
                self.assertEqual(started["type"], "OK")

                # A seated player who walks out of the room is still reserved by the match.
                left = guest.request("ROOM_LEAVE", {})
                self.assertEqual(left["type"], "OK")
                busy = guest.request("ROOM_CREATE", {"mode": "classic"})
                self.assertTrue(is_error(busy, "BUSY"), busy)

                play_until_result(clients, timeout=MATCH_TIMEOUT_S)

                again = host.request("ROOM_CREATE", {"mode": "classic"})
                self.assertEqual(again["type"], "OK", again)
            finally:
                for client in clients:
                    client.close()

    def test_relogin_receives_room_state(self):
        with ServerProcess() as server:
            host, uid_h = register_and_login(server, "rehost@test.com", "ReHost", "fox")
            guest, uid_g = register_and_login(server, "reguest@test.com", "ReGuest", "bear")
            fresh = WireClient("127.0.0.1", server.port)
            try:
                created = host.request("ROOM_CREATE", {"mode": "classic"})
                joined = guest.request("ROOM_JOIN", {"code": created["payload"]["roomId"]})
                self.assertEqual(joined["type"], "OK")

                login = fresh.request("LOGIN", {"email": "reguest@test.com",
                                                "password": "password123"})
                self.assertEqual(login["type"], "OK")
                state = fresh.recv_event("ROOM_STATE", timeout=PUSH_TIMEOUT_S)
                self.assertEqual(state["payload"]["roomId"], created["payload"]["roomId"])
                self.assertIn(uid_g, seat_user_ids(state["payload"]))
            finally:
                host.close()
                guest.close()
                fresh.close()


def make_party(inviter, invitee, mode):
    created = inviter.request("PARTY_CREATE", {"mode": mode})
    assert created["type"] == "OK", created
    inviter.recv_event("PARTY_STATE", timeout=PUSH_TIMEOUT_S)
    sent = inviter.request("INVITE_SEND", {
        "userId": invitee.me["userId"], "kind": "party", "mode": mode
    })
    assert sent["type"] == "OK", sent
    invite = invitee.recv_event("INVITE", timeout=PUSH_TIMEOUT_S)["payload"]
    accepted = invitee.request("INVITE_REPLY", {"inviteId": invite["inviteId"], "accept": True})
    assert accepted["type"] == "OK", accepted
    for client in (inviter, invitee):
        recv_until(client, "PARTY_STATE", lambda party: len(party["members"]) == 2)


def close_all(clients):
    for client in clients:
        client.close()


def member_ids(party):
    return [member["userId"] for member in party["members"]]


class TestJoinByCode(unittest.TestCase):
    """One code box: ROOM_JOIN takes the code of a room or of a team room."""

    def test_party_code(self):
        with ServerProcess() as server:
            leader, mate, late = login_many(server, 3)
            leader_id, mate_id = leader.me["userId"], mate.me["userId"]
            try:
                bad = leader.request("PARTY_CREATE", {"mode": "classic"})
                self.assertTrue(is_error(bad, "BAD_REQUEST"), bad)
                created = leader.request("PARTY_CREATE", {"mode": "side"})["payload"]
                self.assertEqual(len(created["code"]), 6)
                # Coming back to the same team room keeps its code.
                self.assertEqual(leader.request("PARTY_CREATE", {"mode": "side"})["payload"],
                                 created)

                joined = mate.request("ROOM_JOIN", {"code": created["code"].lower()})
                self.assertEqual(joined["payload"], created)
                state = recv_until(leader, "PARTY_STATE",
                                   lambda party: len(party["members"]) == 2)["payload"]
                self.assertEqual(member_ids(state), [leader_id, mate_id])
                self.assertTrue(all(member["name"] for member in state["members"]))
                full = late.request("ROOM_JOIN", {"code": created["code"]})
                self.assertTrue(is_error(full, "ROOM_FULL"), full)

                denied = mate.request("PARTY_KICK", {})
                self.assertTrue(is_error(denied, "FORBIDDEN"), denied)
                self.assertEqual(leader.request("PARTY_KICK", {})["type"], "OK")
                recv_until_type(mate, "KICKED")
                state = recv_until(leader, "PARTY_STATE",
                                   lambda party: len(party["members"]) == 1)["payload"]
                self.assertEqual(state["code"], created["code"])

                # The leader leaves and the teammate inherits the room.
                self.assertEqual(late.request("ROOM_JOIN", {"code": created["code"]})["type"], "OK")
                leader.request("PARTY_LEAVE", {})
                state = recv_until(late, "PARTY_STATE",
                                   lambda party: len(party["members"]) == 1)["payload"]
                self.assertEqual(state["leaderId"], late.me["userId"])
            finally:
                close_all([leader, mate, late])

    def test_queued_party_cannot_be_joined(self):
        with ServerProcess() as server:
            leader, mate = login_many(server, 2)
            try:
                code = leader.request("PARTY_CREATE", {"mode": "2v2"})["payload"]["code"]
                self.assertEqual(leader.request("QUEUE_JOIN", {"mode": "2v2"})["type"], "OK")
                busy = mate.request("ROOM_JOIN", {"code": code})
                self.assertTrue(is_error(busy, "BUSY"), busy)
            finally:
                close_all([leader, mate])

    def test_invite_ends_when_inviter_leaves_party(self):
        with ServerProcess() as server:
            leader, mate = login_many(server, 2)
            try:
                leader.request("PARTY_CREATE", {"mode": "2v2"})
                sent = leader.request("INVITE_SEND", {
                    "userId": mate.me["userId"], "kind": "party", "mode": "2v2"})
                self.assertEqual(sent["type"], "OK", sent)
                leader.request("PARTY_LEAVE", {})
                late = mate.request("INVITE_REPLY", {
                    "inviteId": sent["payload"]["inviteId"], "accept": True})
                self.assertTrue(is_error(late, "NOT_FOUND"), late)
                # Neither player was pulled into a party, so both can queue anywhere.
                for client in (leader, mate):
                    queued = client.request("QUEUE_JOIN", {"mode": "classic"})
                    self.assertEqual(queued["type"], "OK", queued)
            finally:
                close_all([leader, mate])

    def test_waiting_alone_can_move(self):
        with ServerProcess() as server:
            host, guest, third = login_many(server, 3)
            try:
                code = host.request("ROOM_CREATE", {"mode": "draft"})["payload"]["code"]
                own = guest.request("PARTY_CREATE", {"mode": "2v2"})["payload"]["code"]
                missing = guest.request("ROOM_JOIN", {"code": "ZZZZZZ"})
                self.assertTrue(is_error(missing, "NOT_FOUND"), missing)
                # A wrong code did not cost the guest the team room.
                self.assertEqual(guest.request("PARTY_CREATE", {"mode": "2v2"})["payload"]["code"],
                                 own)
                # Alone in a team room, the guest can still be invited and move over.
                invite_id = invite_room(host, guest)["payload"]["inviteId"]
                self.assertEqual(guest.request("INVITE_REPLY", {
                    "inviteId": invite_id, "accept": True})["type"], "OK")
                gone = third.request("ROOM_JOIN", {"code": own})
                self.assertTrue(is_error(gone, "NOT_FOUND"), gone)
                # Sitting with someone else, neither may be moved without leaving first.
                other = third.request("PARTY_CREATE", {"mode": "side"})["payload"]["code"]
                busy = guest.request("ROOM_JOIN", {"code": other})
                self.assertTrue(is_error(busy, "BUSY"), busy)
                again = guest.request("ROOM_JOIN", {"code": code})
                self.assertTrue(is_error(again, "BUSY"), again)
            finally:
                close_all([host, guest, third])


class TestSeatSwap(unittest.TestCase):
    def test_swap_needs_consent(self):
        with ServerProcess() as server:
            host, guest = login_many(server, 2)
            host_id, guest_id = host.me["userId"], guest.me["userId"]
            try:
                code = host.request("ROOM_CREATE", {"mode": "2v2"})["payload"]["roomId"]
                guest_seat = guest.request("ROOM_JOIN", {"code": code})["payload"]["seat"]

                asked = guest.request("SEAT_SWAP", {"seat": 0})
                self.assertEqual(asked["payload"], {"pending": True})
                push = host.recv_event("SEAT_SWAP_REQUEST", timeout=PUSH_TIMEOUT_S)["payload"]
                self.assertEqual(push, {"userId": guest_id})
                again = guest.request("SEAT_SWAP", {"seat": 0})
                self.assertTrue(is_error(again, "RATE_LIMITED"), again)

                self.assertEqual(host.request("SEAT_SWAP_REPLY", {
                    "userId": guest_id, "accept": True})["type"], "OK")
                result = guest.recv_event("SEAT_SWAP_RESULT", timeout=PUSH_TIMEOUT_S)["payload"]
                self.assertEqual(result, {"userId": host_id, "accepted": True})
                for client in (host, guest):
                    state = recv_until(client, "ROOM_STATE",
                                       lambda room: room["hostSeat"] == guest_seat)["payload"]
                    self.assertEqual(state["seats"][0]["userId"], guest_id)
                    self.assertEqual(state["seats"][guest_seat]["userId"], host_id)
            finally:
                close_all([host, guest])

    def test_declined_and_empty_seats(self):
        with ServerProcess() as server:
            host, guest = login_many(server, 2)
            guest_id = guest.me["userId"]
            try:
                code = host.request("ROOM_CREATE", {"mode": "classic"})["payload"]["roomId"]
                guest_seat = guest.request("ROOM_JOIN", {"code": code})["payload"]["seat"]
                guest.request("SEAT_SWAP", {"seat": 0})
                host.request("SEAT_SWAP_REPLY", {"userId": guest_id, "accept": False})
                result = guest.recv_event("SEAT_SWAP_RESULT", timeout=PUSH_TIMEOUT_S)["payload"]
                self.assertIs(result["accepted"], False)

                empty = next(seat for seat in (1, 2, 3) if seat != guest_seat)
                moved = guest.request("SEAT_SWAP", {"seat": empty})
                self.assertEqual(moved["payload"], {"pending": False})
                state = recv_until(host, "ROOM_STATE",
                                   lambda room: room["seats"][empty] is not None)["payload"]
                self.assertEqual(state["seats"][empty]["userId"], guest_id)
                self.assertIsNone(state["seats"][guest_seat])
            finally:
                close_all([host, guest])


def invite_room(sender, recipient):
    return sender.request("INVITE_SEND", {"userId": recipient.me["userId"], "kind": "room"})


class TestInviteLimits(unittest.TestCase):
    def test_repeat_invite_is_limited(self):
        with ServerProcess() as server:
            host, guest, other = login_many(server, 3)
            try:
                host.request("ROOM_CREATE", {"mode": "classic"})
                sent = invite_room(host, guest)
                self.assertEqual(sent["type"], "OK", sent)
                invite_id = sent["payload"]["inviteId"]
                again = invite_room(host, guest)
                self.assertTrue(is_error(again, "RATE_LIMITED"), again)
                # The limit is per pair, so another friend can still be invited.
                self.assertEqual(invite_room(host, other)["type"], "OK")

                declined = guest.request("INVITE_REPLY", {"inviteId": invite_id, "accept": False})
                self.assertEqual(declined["type"], "OK", declined)
                result = host.recv_event("INVITE_RESULT", timeout=PUSH_TIMEOUT_S)["payload"]
                self.assertEqual(result, {"inviteId": invite_id, "accepted": False})
                after_decline = invite_room(host, guest)
                self.assertTrue(is_error(after_decline, "RATE_LIMITED"), after_decline)
            finally:
                close_all([host, guest, other])

    def test_accept_notifies_sender_and_allows_new_invite(self):
        with ServerProcess() as server:
            host, guest = login_many(server, 2)
            try:
                host.request("ROOM_CREATE", {"mode": "classic"})
                invite_id = invite_room(host, guest)["payload"]["inviteId"]
                accepted = guest.request("INVITE_REPLY", {"inviteId": invite_id, "accept": True})
                self.assertEqual(accepted["type"], "OK", accepted)
                result = host.recv_event("INVITE_RESULT", timeout=PUSH_TIMEOUT_S)["payload"]
                self.assertEqual(result, {"inviteId": invite_id, "accepted": True})
                self.assertEqual(guest.request("ROOM_LEAVE", {})["type"], "OK")
                self.assertEqual(invite_room(host, guest)["type"], "OK")
            finally:
                close_all([host, guest])

    def test_busy_users_cannot_be_invited(self):
        with ServerProcess() as server:
            host, queued, hosting, seated = login_many(server, 4)
            try:
                host.request("ROOM_CREATE", {"mode": "classic"})
                self.assertEqual(queued.request("QUEUE_JOIN", {"mode": "classic"})["type"], "OK")
                busy = invite_room(host, queued)
                self.assertTrue(is_error(busy, "BUSY"), busy)
                # A party invite must not pull someone out of the room they are sitting in.
                code = hosting.request("ROOM_CREATE", {"mode": "classic"})["payload"]["code"]
                self.assertEqual(seated.request("ROOM_JOIN", {"code": code})["type"], "OK")
                busy = queued.request("INVITE_SEND", {
                    "userId": hosting.me["userId"], "kind": "party", "mode": "2v2"})
                self.assertTrue(is_error(busy, "BUSY"), busy)
            finally:
                close_all([host, queued, hosting, seated])


class TestSessionLeave(unittest.TestCase):
    """Spec §5: a user who leaves (LOGOUT or another account on the socket)
    outside a match drops queue, invites and room/party membership at once."""

    def test_logout_leaves_waiting_room(self):
        with ServerProcess() as server:
            host, guest = login_many(server, 2)
            try:
                created = host.request("ROOM_CREATE", {"mode": "classic"})
                joined = guest.request("ROOM_JOIN", {"code": created["payload"]["roomId"]})
                self.assertEqual(joined["type"], "OK", joined)
                guest_id = guest.me["userId"]
                recv_until(host, "ROOM_STATE", lambda room: guest_id in seat_user_ids(room))

                self.assertEqual(guest.request("LOGOUT", {})["type"], "OK")
                state = recv_until(host, "ROOM_STATE",
                                   lambda room: guest_id not in seat_user_ids(room))
                self.assertEqual(seat_user_ids(state["payload"]), [host.me["userId"]])
            finally:
                close_all([host, guest])

    def test_logout_leaves_party(self):
        with ServerProcess() as server:
            leader, partner = login_many(server, 2)
            try:
                make_party(leader, partner, "2v2")
                self.assertEqual(partner.request("LOGOUT", {})["type"], "OK")
                remaining = recv_until(leader, "PARTY_STATE",
                                       lambda party: len(party["members"]) == 1)
                self.assertEqual(member_ids(remaining["payload"]), [leader.me["userId"]])
            finally:
                close_all([leader, partner])

    def test_logout_leaves_queue(self):
        with ServerProcess() as server:
            leaver, stayer = login_many(server, 2)
            try:
                for client in (leaver, stayer):
                    joined = client.request("QUEUE_JOIN", {"mode": "classic"})
                    self.assertEqual(joined["type"], "OK", joined)
                self.assertEqual(leaver.request("LOGOUT", {})["type"], "OK")
                # Pushed before the LOGOUT reply, while the session still exists.
                gone = recv_until(leaver, "QUEUE_STATE", lambda queue: not queue["active"])
                self.assertEqual(gone["payload"]["mode"], "classic")
                stayer_id = stayer.me["userId"]
                remaining = recv_until(
                    stayer, "QUEUE_STATE",
                    lambda queue: queue["active"] and queue["waiting"] == 1)
                self.assertEqual([player["userId"] for player in remaining["payload"]["players"]],
                                 [stayer_id])
                self.assertEqual(remaining["payload"]["mode"], "classic")
            finally:
                close_all([leaver, stayer])

    def test_login_other_account_leaves_room(self):
        with ServerProcess() as server:
            host, first, second = login_many(server, 3)
            second.close()
            try:
                code = host.request("ROOM_CREATE", {"mode": "classic"})["payload"]["roomId"]
                self.assertEqual(first.request("ROOM_JOIN", {"code": code})["type"], "OK")
                first_id, second_id = first.me["userId"], second.me["userId"]
                recv_until(host, "ROOM_STATE", lambda room: first_id in seat_user_ids(room))

                switched = first.request("LOGIN", {"email": second.email,
                                                   "password": second.password})
                self.assertEqual(switched["type"], "OK", switched)
                self.assertEqual(switched["payload"]["me"]["userId"], second_id)
                recv_until(host, "ROOM_STATE", lambda room: first_id not in seat_user_ids(room))

                # The socket now acts only as the second account.
                self.assertEqual(first.request("ROOM_JOIN", {"code": code})["type"], "OK")
                recv_until(host, "ROOM_STATE", lambda room: second_id in seat_user_ids(room))
                first.close()
                state = recv_until(host, "ROOM_STATE",
                                   lambda room: second_id not in seat_user_ids(room))
                self.assertEqual(seat_user_ids(state["payload"]), [host.me["userId"]])

                # The replaced account was logged out, not left bound to the socket.
                probe = WireClient("127.0.0.1", server.port)
                try:
                    resumed = probe.request("RESUME", {"token": first.token})
                    self.assertTrue(is_error(resumed, "UNAUTHENTICATED"), resumed)
                finally:
                    probe.close()
            finally:
                close_all([host, first, second])

    def test_resume_other_account_leaves_room(self):
        with ServerProcess() as server:
            host, first, second = login_many(server, 3)
            # Dropping the socket keeps the session, so its token can RESUME.
            second.close()
            try:
                code = host.request("ROOM_CREATE", {"mode": "classic"})["payload"]["roomId"]
                self.assertEqual(first.request("ROOM_JOIN", {"code": code})["type"], "OK")
                first_id = first.me["userId"]
                recv_until(host, "ROOM_STATE", lambda room: first_id in seat_user_ids(room))

                resumed = first.request("RESUME", {"token": second.token})
                self.assertEqual(resumed["type"], "OK", resumed)
                self.assertEqual(resumed["payload"]["me"]["userId"], second.me["userId"])
                recv_until(host, "ROOM_STATE", lambda room: first_id not in seat_user_ids(room))
            finally:
                close_all([host, first, second])

if __name__ == "__main__":
    unittest.main()
