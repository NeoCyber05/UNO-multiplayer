// Khớp với INVITE_TIMEOUT_MS và SWAP_TIMEOUT_MS của server.
export const INVITE_TIMEOUT_MS = 30000;
export const INVITE_HISTORY_MAX = 20;

/** Thêm lời mời mới nhất lên đầu, bỏ bớt lời mời cũ nhất khi lịch sử đầy. */
export function addInvite(invites, invite) {
  return [{ status: 'pending', ...invite }, ...invites.filter((item) => item.inviteId !== invite.inviteId)]
    .slice(0, INVITE_HISTORY_MAX);
}

export function settleInvite(invites, inviteId, status) {
  return invites.map((invite) => (invite.inviteId === inviteId ? { ...invite, status } : invite));
}

/** Server hủy mọi lời mời đang chờ khi phiên ngắt, nên lịch sử không giữ chúng ở "đang chờ". */
export function expirePending(invites) {
  return invites.map((invite) => (invite.status === 'pending' ? { ...invite, status: 'expired' } : invite));
}

/** Mốc muộn nhất mà một lời mời còn chờ, 0 nếu không còn lời mời nào chờ. */
export function lastDeadline(invites) {
  return Math.max(0, ...invites.filter((invite) => invite.status === 'pending')
    .map((invite) => invite.receivedAt + INVITE_TIMEOUT_MS));
}

/** Tính trạng thái và số giây còn lại tại thời điểm now (cùng đồng hồ performance.now với receivedAt). */
export function inviteAt(invite, now) {
  if (invite.status !== 'pending') return { ...invite, secondsLeft: 0 };
  const left = Math.min(INVITE_TIMEOUT_MS, INVITE_TIMEOUT_MS - (now - invite.receivedAt));
  return left > 0
    ? { ...invite, secondsLeft: Math.ceil(left / 1000) }
    : { ...invite, status: 'expired', secondsLeft: 0 };
}
