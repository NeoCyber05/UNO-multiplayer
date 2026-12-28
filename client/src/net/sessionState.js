import { addInvite, expirePending, settleInvite } from './invites';

export const initialSession = {
  me: null, connection: 'connecting', room: null, party: null, queue: null,
  game: null, receivedAt: 0, result: null, friends: [], leaderboard: [], profile: null,
  // invites giữ cả lời mời đã trả lời để làm lịch sử trong lúc app đang mở.
  invites: [], declinedInvite: null, chat: null,
  // Yêu cầu đổi chỗ đang chờ trong phòng hiện tại, mỗi người và mỗi chiều một yêu cầu.
  swaps: [], declinedSwap: null,
  // Vừa bị mời ra khỏi phòng và chưa đọc thông báo.
  kicked: false,
};

export const stateEvents = [
  'CONNECTION_STATE', 'SERVER_SHUTDOWN', 'ROOM_STATE', 'PARTY_STATE', 'QUEUE_STATE',
  'GAME_STATE', 'MATCH_RESULT', 'GAME_CHAT', 'FRIEND_STATE', 'PROFILE_STATE', 'INVITE',
  'INVITE_RESULT', 'SEAT_SWAP_REQUEST', 'SEAT_SWAP_RESULT', 'KICKED',
];

const noRoom = { room: null, swaps: [], declinedSwap: null };

const withoutSwap = (swaps, userId, outgoing) =>
  swaps.filter((swap) => swap.userId !== userId || swap.outgoing !== outgoing);
const addSwap = (swaps, userId, outgoing, receivedAt) =>
  [...withoutSwap(swaps, userId, outgoing), { userId, outgoing, status: 'pending', receivedAt }];

function newer(current, next, id) {
  return !current || current[id] !== next[id] || next.revision == null || next.revision > current.revision;
}

export function sessionReducer(state, { type, payload, receivedAt }) {
  switch (type) {
    case 'CONNECTION_STATE': {
      const { status } = payload;
      const reset = status === 'reconnecting' || status === 'disconnected';
      return {
        ...state,
        ...(reset && { ...noRoom, queue: null, party: null, invites: expirePending(state.invites), game: null, receivedAt: 0, chat: null }),
        connection: status,
      };
    }
    case 'SERVER_SHUTDOWN':
      return { ...state, connection: 'disconnected' };
    case 'AUTH_OK':
      return { ...state, me: payload, connection: 'connected' };
    case 'AUTH_CLEAR':
      return { ...initialSession, connection: state.connection };
    case 'ROOM_STATE': {
      if (payload && !newer(state.room, payload, 'roomId')) return state;
      const seated = state.me && payload?.seats.some((seat) => seat?.userId === state.me.userId);
      if (!seated) return { ...state, ...noRoom };
      // Người kia đã rời phòng thì yêu cầu đổi chỗ với họ cũng hết hiệu lực.
      const swaps = state.swaps.filter((swap) => payload.seats.some((seat) => seat?.userId === swap.userId));
      // Mỗi người chỉ ở một phòng hoặc một tổ đội.
      return { ...state, room: payload, swaps, party: null };
    }
    case 'PARTY_STATE':
      if (payload && !newer(state.party, payload, 'partyId')) return state;
      if (!payload?.members.length) return { ...state, party: null };
      return { ...state, ...noRoom, party: payload };
    case 'QUEUE_STATE':
      if (!payload) return { ...state, queue: null };
      // since là mốc vào hàng tính theo đồng hồ máy này, để thời gian chờ chạy tiếp giữa hai bản tin.
      return newer(state.queue, payload, 'mode')
        ? { ...state, queue: { ...payload, since: receivedAt - (payload.waitedMs ?? 0) } } : state;
    case 'GAME_STATE':
      if (!payload || newer(state.game, payload, 'matchId')) {
        const newMatch = payload?.matchId !== state.game?.matchId;
        return {
          ...state, game: payload, receivedAt, chat: newMatch ? null : state.chat,
          result: newMatch && payload ? null : state.result,
        };
      }
      return state;
    case 'MATCH_LEFT':
      // Bỏ trận là thua ngay nên ELO đổi luôn, không có MATCH_RESULT.
      return { ...state, me: { ...state.me, elo: payload.elo ?? state.me.elo }, ...noRoom, game: null, chat: null };
    case 'GAME_CHAT':
      return { ...state, chat: { ...payload, receivedAt } };
    case 'MATCH_RESULT': {
      if (payload.matchId !== state.game?.matchId) return state;
      const viewerSeat = state.game.viewerSeat;
      const player = payload.players.find((item) => item.seat === viewerSeat);
      const me = state.me && player ? { ...state.me, elo: player.eloAfter } : state.me;
      return { ...state, me, result: { ...payload, viewerSeat }, ...noRoom, queue: null };
    }
    case 'FRIEND_STATE':
      return { ...state, friends: payload.friends ?? [] };
    case 'LEADERBOARD_STATE':
      return { ...state, leaderboard: payload.entries ?? [] };
    case 'PROFILE_STATE':
      return {
        ...state,
        profile: payload.userId === state.profile?.userId ? { ...state.profile, ...payload } : payload,
        me: payload.userId === state.me?.userId ? { ...state.me, ...payload } : state.me,
      };
    case 'INVITE':
      return {
        ...state,
        invites: addInvite(state.invites, {
          inviteId: payload.inviteId, outgoing: false, userId: payload.senderId, name: payload.senderName,
          kind: payload.kind, mode: payload.mode, receivedAt,
        }),
      };
    case 'INVITE_SENT':
      return {
        ...state,
        invites: addInvite(state.invites, {
          inviteId: payload.inviteId, outgoing: true, userId: payload.userId,
          name: state.friends.find((friend) => friend.userId === payload.userId)?.name ?? `UNO#${payload.userId}`,
          kind: payload.kind, mode: payload.mode, receivedAt,
        }),
      };
    case 'INVITE_RESULT': {
      const invite = state.invites.find((item) => item.inviteId === payload.inviteId);
      return {
        ...state,
        invites: settleInvite(state.invites, payload.inviteId, payload.accepted ? 'accepted' : 'declined'),
        declinedInvite: invite?.outgoing && !payload.accepted ? invite : state.declinedInvite,
      };
    }
    case 'SEAT_SWAP_REQUEST':
      return { ...state, swaps: addSwap(state.swaps, payload.userId, false, receivedAt) };
    case 'SEAT_SWAP_SENT':
      return { ...state, swaps: addSwap(state.swaps, payload.userId, true, receivedAt) };
    case 'SEAT_SWAP_ANSWERED':
      return { ...state, swaps: withoutSwap(state.swaps, payload, false) };
    case 'SEAT_SWAP_RESULT':
      return {
        ...state,
        swaps: withoutSwap(state.swaps, payload.userId, true),
        declinedSwap: payload.accepted ? null : { userId: payload.userId, receivedAt },
      };
    case 'KICKED':
      return { ...state, kicked: true };
    case 'KICKED_SEEN':
      return { ...state, kicked: false };
    case 'INVITE_EXPIRED':
      return { ...state, invites: settleInvite(state.invites, payload, 'expired') };
    default:
      return state;
  }
}

export async function resumeWithToken(bridge, tokenRef, receive) {
  const token = tokenRef.current;
  if (!token) return;
  try {
    const res = await bridge.request('RESUME', { token });
    if (res?.me) receive('AUTH_OK', res.me);
  } catch (error) {
    if (error?.code === 'UNAUTHENTICATED' || error?.code === 'BAD_REQUEST') {
      tokenRef.current = null;
      receive('AUTH_CLEAR');
    }
  }
}
