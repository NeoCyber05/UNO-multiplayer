import { useSession } from '../net/session';
import { INVALID_DISPLAY_NAME, validDisplayName } from '../net/displayName';

const presence = {
  idle: 'Rảnh', online: 'Đang ở sảnh chờ', in_match: 'Đang trong trận', offline: 'Offline',
};

export function asPerson(player) {
  return {
    ...player, id: player.userId ?? player.id,
    initials: player.name?.slice(0, 2).toUpperCase(),
  };
}

export function useSocial() {
  const session = useSession();
  const me = session.me && asPerson(session.me);
  const friends = session.friends.map((friend) => {
    const status = friend.presence ?? friend.status ?? 'offline';
    const online = session.connection === 'connected' && (friend.online ?? status !== 'offline');
    // Chưa chấp nhận kết bạn thì chưa được biết trạng thái, nên chỉ nêu lời mời.
    if (friend.pending) {
      return {
        ...asPerson(friend), online: false,
        status: friend.incoming ? 'Muốn kết bạn với bạn' : 'Đã gửi lời mời kết bạn',
      };
    }
    return { ...asPerson(friend), online, status: online ? presence[status] ?? status : 'Offline' };
  });
  const friendState = (id) => {
    const friend = friends.find((entry) => entry.id === id);
    return friend ? (friend.pending ? 'pending' : 'friend') : 'none';
  };
  const sendFriendRequest = (person) => session.request('FRIEND_REQUEST', {
    tag: person.tag ?? `UNO#${person.id}`,
  });
  const removeFriend = (person) => session.request('FRIEND_REMOVE', { userId: person.id });
  const updateProfile = async ({ name = me.name, avatar = me.avatar }) => {
    const displayName = name === me.name ? name : name.trim();
    // Giữ nguyên tên cũ khi người chơi chỉ đổi avatar.
    if (displayName !== me.name && !validDisplayName(displayName)) {
      throw new Error(INVALID_DISPLAY_NAME);
    }
    const response = await session.request('PROFILE_UPDATE', { name: displayName, avatar });
    if (!response.profile) {
      const updated = await session.request('PROFILE_GET');
      if (updated.profile ?? updated.userId) session.receive('PROFILE_STATE', updated.profile ?? updated);
    }
  };
  return { me, friends, friendState, sendFriendRequest, removeFriend, updateProfile };
}
