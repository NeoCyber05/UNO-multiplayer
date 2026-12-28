import { useSession } from '../net/session';
import { inviteAt, lastDeadline } from '../net/invites';
import useNow from './useNow';

/** Lịch sử lời mời với trạng thái tính theo giờ hiện tại. */
export default function useInvites() {
  const { invites: saved } = useSession();
  const now = useNow(lastDeadline(saved));
  const invites = saved.map((invite) => inviteAt(invite, now));
  const isInvited = (userId) => invites.some((invite) =>
    invite.outgoing && invite.userId === userId && invite.status === 'pending');
  return { invites, isInvited };
}
