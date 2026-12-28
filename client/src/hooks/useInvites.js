import { useEffect, useState } from 'react';
import { useSession } from '../net/session';
import { inviteAt } from '../net/invites';

/** Lịch sử lời mời với trạng thái tính theo giờ hiện tại, tự đếm ngược khi còn lời mời đang chờ. */
export default function useInvites() {
  const { invites: saved } = useSession();
  const [now, setNow] = useState(() => performance.now());
  const invites = saved.map((invite) => inviteAt(invite, now));
  const waiting = invites.some((invite) => invite.status === 'pending');

  useEffect(() => {
    if (!waiting) return undefined;
    const tick = () => setNow(performance.now());
    tick();
    const timer = setInterval(tick, 1000);
    return () => clearInterval(timer);
  }, [saved, waiting]);

  const isInvited = (userId) => invites.some((invite) =>
    invite.outgoing && invite.userId === userId && invite.status === 'pending');
  return { invites, isInvited };
}
