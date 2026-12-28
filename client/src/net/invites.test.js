import { expect, it } from 'vitest';
import { INVITE_HISTORY_MAX, inviteAt } from './invites';
import { initialSession, sessionReducer } from './sessionState';

const incoming = { inviteId: 'in', senderId: '2', senderName: 'Minh', kind: 'party', mode: '2v2' };
const received = { type: 'INVITE', payload: incoming, receivedAt: 1000 };
const sent = { type: 'INVITE_SENT', payload: { inviteId: 'out', userId: '3', kind: 'room' }, receivedAt: 2000 };
const start = { ...initialSession, me: { userId: '1' }, friends: [{ userId: '3', name: 'Lan' }] };
const play = (...events) => events.reduce(sessionReducer, start);

it('keeps received and sent invites, newest first', () => {
  expect(play(received, sent).invites).toEqual([
    { inviteId: 'out', outgoing: true, userId: '3', name: 'Lan', kind: 'room', mode: undefined, status: 'pending', receivedAt: 2000 },
    { inviteId: 'in', outgoing: false, userId: '2', name: 'Minh', kind: 'party', mode: '2v2', status: 'pending', receivedAt: 1000 },
  ]);
});

it('records the answer and announces a refusal to the sender only', () => {
  const declined = play(received, sent,
    { type: 'INVITE_RESULT', payload: { inviteId: 'out', accepted: false } },
    { type: 'INVITE_RESULT', payload: { inviteId: 'in', accepted: false } });
  expect(declined.invites.map((invite) => invite.status)).toEqual(['declined', 'declined']);
  expect(declined.declinedInvite.inviteId).toBe('out');
  const accepted = play(sent, { type: 'INVITE_RESULT', payload: { inviteId: 'out', accepted: true } });
  expect(accepted.invites[0].status).toBe('accepted');
  expect(accepted.declinedInvite).toBeNull();
});

it('expires a pending invite after 30 seconds', () => {
  const [invite] = play(received).invites;
  expect(inviteAt(invite, 1000)).toMatchObject({ status: 'pending', secondsLeft: 30 });
  expect(inviteAt(invite, 30999)).toMatchObject({ status: 'pending', secondsLeft: 1 });
  expect(inviteAt(invite, 31000)).toMatchObject({ status: 'expired', secondsLeft: 0 });
  expect(inviteAt({ ...invite, status: 'accepted' }, 99999).status).toBe('accepted');
});

it('keeps history across a reconnect but not a logout', () => {
  const accepted = { type: 'INVITE_RESULT', payload: { inviteId: 'in', accepted: true } };
  const lost = play(received, accepted, sent, { type: 'CONNECTION_STATE', payload: { status: 'reconnecting' } });
  expect(lost.invites.map((invite) => invite.status)).toEqual(['expired', 'accepted']);
  expect(sessionReducer(lost, { type: 'AUTH_CLEAR' }).invites).toEqual([]);
});

it('limits the history length', () => {
  const events = Array.from({ length: INVITE_HISTORY_MAX + 5 }, (_, index) => ({
    ...received, payload: { ...incoming, inviteId: String(index) },
  }));
  const { invites } = play(...events);
  expect(invites).toHaveLength(INVITE_HISTORY_MAX);
  expect(invites[0].inviteId).toBe(String(INVITE_HISTORY_MAX + 4));
});
