import { expect, it, vi } from 'vitest';
import { initialSession, resumeWithToken, sessionReducer } from './sessionState';
import { RANKS, rankOf } from '../data/ranks';

it('accepts only newer state for each room and game', () => {
  const room = { roomId: 'ROOM01', code: 'ROOM01', revision: 2, hostSeat: 1, seats: [{ userId: '1' }] };
  const game = { matchId: 'match', revision: 3 };
  const messages = [
    { type: 'AUTH_OK', payload: { userId: '1' } },
    { type: 'ROOM_STATE', payload: room },
    { type: 'ROOM_STATE', payload: { ...room, revision: 1, hostSeat: 0 } },
    { type: 'GAME_STATE', payload: game },
    { type: 'GAME_STATE', payload: { ...game, turn: 3 } },
  ];
  const session = messages.reduce(sessionReducer, initialSession);
  expect(session.room).toEqual(room);
  expect(session.game).toEqual(game);
});

it('uses server auth, connection, profile and queue updates', () => {
  expect(sessionReducer(initialSession, { type: 'ERROR' }).me).toBeNull();
  const session = [
    { type: 'AUTH_OK', payload: { userId: '1', name: 'Bách' } },
    { type: 'QUEUE_STATE', payload: { mode: 'side', active: true, revision: 1 } },
    { type: 'PROFILE_STATE', payload: { userId: '1', name: 'Tên mới' } },
    { type: 'CONNECTION_STATE', payload: { status: 'disconnected' } },
  ].reduce(sessionReducer, initialSession);
  expect(session.me.name).toBe('Tên mới');
  expect(session.connection).toBe('disconnected');
  expect(session.queue).toBeNull();
  expect(sessionReducer(initialSession, {
    type: 'QUEUE_STATE', payload: { mode: 'side', active: true, revision: 1 },
  }).queue.mode).toBe('side');
  expect(session.leaderboard).toEqual([]);
  expect(RANKS.map((rank) => rank.key)).toEqual(['bronze', 'silver', 'gold', 'diamond']);
  expect(rankOf(1799).key).toBe('gold');
  expect(rankOf(1800).key).toBe('diamond');
});

it('counts queue waiting time from the server value', () => {
  const session = sessionReducer(initialSession, {
    type: 'QUEUE_STATE', payload: { mode: 'side', active: true, revision: 1, waitedMs: 7000 }, receivedAt: 10000,
  });
  expect(session.queue.since).toBe(3000);
  expect(sessionReducer(session, { type: 'QUEUE_STATE', payload: null }).queue).toBeNull();
});

it('clears stale membership and game state before applying RESUME snapshots', () => {
  const me = { userId: '1' };
  const game = { matchId: 'match', revision: 3 };
  const before = {
    ...initialSession, me, connection: 'connected', game, receivedAt: 500,
    room: { roomId: 'room' }, party: { partyId: 'party' },
    queue: { mode: 'classic', active: true }, invites: [{ inviteId: 'invite', status: 'pending' }], chat: {},
  };
  const offline = sessionReducer(before, { type: 'CONNECTION_STATE', payload: { status: 'reconnecting' } });
  expect(offline).toMatchObject({
    me, connection: 'reconnecting', room: null, party: null, queue: null,
    game: null, invites: [{ inviteId: 'invite', status: 'expired' }], chat: null,
  });
  const resumed = [
    { type: 'AUTH_OK', payload: me },
    { type: 'GAME_STATE', payload: game, receivedAt: 1500 },
  ].reduce(sessionReducer, offline);
  expect(resumed).toMatchObject({ connection: 'connected', game, receivedAt: 1500, room: null });
});

it('drops membership when the server dissolves the party or removes our seat', () => {
  const room = { roomId: 'room', revision: 2, seats: [{ userId: '1' }, { userId: '2' }] };
  const party = { partyId: 'party', revision: 2, members: ['1', '2'] };
  const before = { ...initialSession, me: { userId: '1' }, room, party };
  const kicked = { ...room, revision: 3, seats: [null, { userId: '2' }] };
  const dissolved = { ...party, revision: 3, leaderId: '0', members: [] };
  expect(sessionReducer(before, { type: 'ROOM_STATE', payload: { ...kicked, revision: 1 } })).toBe(before);
  expect(sessionReducer(before, { type: 'PARTY_STATE', payload: { ...dissolved, revision: 1 } })).toBe(before);
  expect(sessionReducer(before, { type: 'ROOM_STATE', payload: kicked }).room).toBeNull();
  expect(sessionReducer(before, { type: 'PARTY_STATE', payload: dissolved }).party).toBeNull();
});

it('keeps one place at a time and remembers being removed until it is read', () => {
  const me = { userId: '1' };
  const room = { roomId: 'room', revision: 1, seats: [me, null, null, null] };
  const party = { partyId: 7, revision: 1, members: [me] };
  const inParty = sessionReducer({ ...initialSession, me, room }, { type: 'PARTY_STATE', payload: party });
  expect(inParty).toMatchObject({ room: null, party });
  const inRoom = sessionReducer(inParty, { type: 'ROOM_STATE', payload: room });
  expect(inRoom).toMatchObject({ room, party: null });
  const removed = [
    { type: 'ROOM_STATE', payload: { ...room, revision: 2, seats: [null, null, null, null] } }, { type: 'KICKED' },
  ].reduce(sessionReducer, inRoom);
  expect(removed).toMatchObject({ room: null, kicked: true });
  expect(sessionReducer(removed, { type: 'KICKED_SEEN' }).kicked).toBe(false);
});

it('tracks seat swap requests until they are answered or the other player leaves', () => {
  const room = { roomId: 'room', revision: 1, seats: [{ userId: '1' }, { userId: '2' }, { userId: '3' }] };
  const start = { ...initialSession, me: { userId: '1' }, room };
  const play = (...events) => events.reduce(sessionReducer, start);
  const asked = { type: 'SEAT_SWAP_REQUEST', payload: { userId: '2' }, receivedAt: 10 };
  const sent = { type: 'SEAT_SWAP_SENT', payload: { userId: '3' }, receivedAt: 20 };
  expect(play(asked, sent).swaps).toEqual([
    { userId: '2', outgoing: false, status: 'pending', receivedAt: 10 },
    { userId: '3', outgoing: true, status: 'pending', receivedAt: 20 },
  ]);
  expect(play(asked, sent, { type: 'SEAT_SWAP_ANSWERED', payload: '2' }).swaps.map((swap) => swap.userId)).toEqual(['3']);
  const declined = play(asked, sent, { type: 'SEAT_SWAP_RESULT', payload: { userId: '3', accepted: false }, receivedAt: 30 });
  expect(declined.swaps.map((swap) => swap.userId)).toEqual(['2']);
  expect(declined.declinedSwap).toEqual({ userId: '3', receivedAt: 30 });
  const left = { ...room, revision: 2, seats: [{ userId: '1' }, null, { userId: '3' }] };
  expect(play(asked, sent, { type: 'ROOM_STATE', payload: left }).swaps.map((swap) => swap.userId)).toEqual(['3']);
  expect(play(asked, { type: 'ROOM_STATE', payload: null }).swaps).toEqual([]);
});

it('resumes session automatically after reconnect when logged in', async () => {
  const tokenRef = { current: 'tok-123' };
  const receive = vi.fn();
  const bridge = { request: vi.fn().mockResolvedValue({ me: { userId: '1', name: 'Alice' } }) };
  await resumeWithToken(bridge, tokenRef, receive);
  expect(bridge.request).toHaveBeenCalledWith('RESUME', { token: 'tok-123' });
  expect(receive).toHaveBeenCalledWith('AUTH_OK', { userId: '1', name: 'Alice' });
  expect(tokenRef.current).toBe('tok-123');
});

it('clears auth and token when resume fails after reconnect', async () => {
  const tokenRef = { current: 'expired-tok' };
  const receive = vi.fn();
  const bridge = { request: vi.fn().mockRejectedValue(Object.assign(new Error('bad'), { code: 'UNAUTHENTICATED' })) };
  await resumeWithToken(bridge, tokenRef, receive);
  expect(bridge.request).toHaveBeenCalledWith('RESUME', { token: 'expired-tok' });
  expect(receive).toHaveBeenCalledWith('AUTH_CLEAR');
  expect(tokenRef.current).toBeNull();
});

it('keeps token when resume fails due to transient disconnect or timeout', async () => {
  const tokenRef = { current: 'valid-tok' };
  const receive = vi.fn();
  const bridge = { request: vi.fn().mockRejectedValue(Object.assign(new Error('drop'), { code: 'DISCONNECTED' })) };
  await resumeWithToken(bridge, tokenRef, receive);
  expect(receive).not.toHaveBeenCalledWith('AUTH_CLEAR');
  expect(tokenRef.current).toBe('valid-tok');
});
