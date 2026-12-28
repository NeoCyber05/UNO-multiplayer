import { useState } from 'react';
import { useLocation, useNavigate } from 'react-router-dom';
import Modal from './Modal.jsx';
import Avatar from './Avatar.jsx';
import { MODES } from '../game/constants';
import useInvites from '../hooks/useInvites';
import { loadSettings } from '../hooks/useSettings';
import { useSocial } from '../context/SocialContext.jsx';
import { useSession } from '../net/session';

/** Lời mời chơi hiện giữa mọi màn hình, trừ bàn chơi để không che lượt đánh. */
export default function InvitePopup() {
  const { pathname } = useLocation();
  const { declinedInvite } = useSession();
  const { invites } = useInvites();
  const allowed = !pathname.startsWith('/game/') && loadSettings().friendInvites;
  // Lịch sử xếp mới nhất trước, còn pop-up hiện lời mời đến trước vì nó hết hạn trước.
  const invite = allowed && invites.findLast((item) => !item.outgoing && item.status === 'pending');

  return (
    <>
      {invite && <InviteDialog key={invite.inviteId} invite={invite} />}
      {declinedInvite && (
        <div key={declinedInvite.inviteId} className="menu-toast" role="status">
          {declinedInvite.name} đã từ chối lời mời
        </div>
      )}
    </>
  );
}

function InviteDialog({ invite }) {
  const navigate = useNavigate();
  const { friends } = useSocial();
  const { request, connection } = useSession();
  const [pending, setPending] = useState(false);
  const [error, setError] = useState('');
  const isRoom = invite.kind === 'room';
  const sender = friends.find((friend) => friend.id === invite.userId) ??
    { name: invite.name, initials: invite.name.slice(0, 2).toUpperCase() };

  const reply = async (accept) => {
    setPending(true);
    setError('');
    try {
      await request('INVITE_REPLY', { inviteId: invite.inviteId, accept });
      if (accept) navigate(isRoom ? '/custom' : `/room/${invite.mode}`);
    } catch (failure) {
      setError(failure.message);
      setPending(false);
    }
  };
  const disabled = pending || connection !== 'connected';

  return (
    <Modal open focusBox label="Lời mời chơi" className="invite-popup">
      <h2 className="display invite-popup__title">Lời mời chơi</h2>
      <Avatar person={sender} size={72} />
      <p className="invite-popup__text">
        <b>{invite.name}</b> mời bạn {isRoom ? 'vào phòng' : `vào tổ đội ${MODES[invite.mode].label}`}
      </p>
      <p className="muted invite-popup__time">Tự đóng sau {invite.secondsLeft} giây</p>
      {error && <p className="invite-popup__error" role="alert">{error}</p>}
      <div className="invite-popup__actions">
        <button type="button" className="btn btn--outline" disabled={disabled} onClick={() => reply(false)}>Từ chối</button>
        <button type="button" className="btn btn--primary" disabled={disabled} onClick={() => reply(true)}>Chấp nhận</button>
      </div>
    </Modal>
  );
}
