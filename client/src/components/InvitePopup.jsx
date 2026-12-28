import { useLocation, useNavigate } from 'react-router-dom';
import ConfirmPopup from './ConfirmPopup.jsx';
import { MODES } from '../game/constants';
import useInvites from '../hooks/useInvites';
import { loadSettings } from '../hooks/useSettings';
import { useSocial } from '../context/SocialContext.jsx';
import { useSession } from '../net/session';

/** Lời mời chơi hiện giữa mọi màn hình, trừ bàn chơi để không che lượt đánh. */
export default function InvitePopup() {
  const { pathname } = useLocation();
  const navigate = useNavigate();
  const { friends } = useSocial();
  const { request, connection, declinedInvite } = useSession();
  const { invites } = useInvites();
  const allowed = !pathname.startsWith('/game/') && loadSettings().friendInvites;
  // Lịch sử xếp mới nhất trước, còn pop-up hiện lời mời đến trước vì nó hết hạn trước.
  const invite = allowed && invites.findLast((item) => !item.outgoing && item.status === 'pending');
  const isRoom = invite && invite.kind === 'room';

  const reply = async (accept) => {
    await request('INVITE_REPLY', { inviteId: invite.inviteId, accept });
    if (accept) navigate(isRoom ? '/custom' : `/room/${invite.mode}`);
  };

  return (
    <>
      {invite && (
        <ConfirmPopup
          key={invite.inviteId}
          title="Lời mời chơi"
          person={friends.find((friend) => friend.id === invite.userId) ??
            { name: invite.name, initials: invite.name.slice(0, 2).toUpperCase() }}
          secondsLeft={invite.secondsLeft}
          disabled={connection !== 'connected'}
          onReply={reply}
        >
          <b>{invite.name}</b> mời bạn {isRoom ? 'vào phòng' : `vào tổ đội ${MODES[invite.mode].label}`}
        </ConfirmPopup>
      )}
      {declinedInvite && (
        <div key={declinedInvite.inviteId} className="menu-toast" role="status">
          {declinedInvite.name} đã từ chối lời mời
        </div>
      )}
    </>
  );
}
