import { useState } from 'react';
import { Navigate } from 'react-router-dom';
import Avatar from '../components/Avatar.jsx';
import ConfirmPopup from '../components/ConfirmPopup.jsx';
import MenuBackground from '../components/MenuBackground.jsx';
import RoomCode from '../components/RoomCode.jsx';
import { IconBack, IconCheck, IconClose } from '../components/Icons.jsx';
import { useSession } from '../net/session';
import { asPerson, useSocial } from '../context/SocialContext.jsx';
import useInvites from '../hooks/useInvites';
import useNow from '../hooks/useNow';
import { inviteAt, lastDeadline } from '../net/invites';
import { BOT_LEVELS } from '../data/mockData';
import { LOBBY_MODES } from '../data/lobbyModes';
import './pages.css';

// Bàn chờ giữ ghế cố định theo server, không xoay về phía người xem, để thấy được mình vừa đổi chỗ.
const RULES = [
  { key: 'classic', label: 'Classic', teams: null },
  { key: '2v2', label: '2 vs 2', teams: ['A', 'B', 'A', 'B'] },
  { key: 'side', label: 'Side to Side', teams: ['A', 'A', 'B', 'B'] },
  { key: 'draft', label: 'UNO Draft', teams: null },
];
const SEAT_POS = ['bottom', 'left', 'top', 'right'];

const levelOf = (key) => BOT_LEVELS.find((l) => l.key === key) ?? BOT_LEVELS[1];

/** Rời phòng, bị mời ra hay mất kết nối đều làm mất dữ liệu phòng, nên trang tự chuyển đi. */
export default function CustomRoom() {
  const { me, room, party } = useSession();
  if (room?.seats.some((seat) => seat?.userId === me.userId)) return <Room room={room} />;
  return <Navigate to={party ? `/room/${party.mode}` : '/lobby'} replace />;
}

function Room({ room }) {
  const { me, friends } = useSocial();
  const { request, receive, connection, swaps: savedSwaps, declinedSwap } = useSession();
  const { isInvited } = useInvites();
  const now = useNow(lastDeadline(savedSwaps));
  const swaps = savedSwaps.map((swap) => inviteAt(swap, now)).filter((swap) => swap.status === 'pending');
  const friendList = friends.filter((friend) => !friend.pending);
  const [toast, setToast] = useState(null);
  const [pending, setPending] = useState(false);

  const { seats } = room;
  const rule = RULES.find((item) => item.key === room.mode);
  const mySeat = seats.findIndex((seat) => seat?.userId === me.id);
  const isHost = room.hostSeat === mySeat;
  const available = connection === 'connected' && !pending;
  const filled = seats.filter(Boolean).length;
  const notify = (text) => setToast({ id: performance.now(), text });
  const inRoom = (friend) => seats.some((seat) => seat?.userId === friend.id);
  const seatedPerson = (userId) => asPerson(seats.find((seat) => seat?.userId === userId));
  const incomingSwap = swaps.find((swap) => !swap.outgoing);
  const sentSwap = swaps.find((swap) => swap.outgoing);
  // Hai thông báo nằm cùng một chỗ nên chỉ hiện cái đến sau.
  const showDeclined = declinedSwap && inRoom({ id: declinedSwap.userId }) &&
    declinedSwap.receivedAt > (toast?.id ?? 0);

  const run = async (operation) => {
    if (!available) return false;
    setPending(true);
    try {
      await operation();
      return true;
    } catch (error) {
      notify(error.message);
      return false;
    } finally {
      setPending(false);
    }
  };
  const command = (type, payload) => run(() => request(type, payload));
  const invite = async (friend) => {
    if (await command('INVITE_SEND', { userId: friend.id, kind: 'room' })) {
      notify(`Đã gửi lời mời tới ${friend.name}`);
    }
  };
  const swapSeat = (seat, occupant) => run(async () => {
    const { pending: waiting } = await request('SEAT_SWAP', { seat });
    if (!waiting) return;
    receive('SEAT_SWAP_SENT', { userId: occupant.userId });
    notify(`Đã gửi yêu cầu đổi chỗ tới ${occupant.name}`);
  });

  return (
    <div className="screen custom-room">
      <MenuBackground />

      <header className="page-head">
        <button type="button" className="icon-btn" disabled={!available} onClick={() => command('ROOM_LEAVE')} aria-label="Quay lại">
          <IconBack />
        </button>
        <div style={{ flexGrow: 1 }}>
          <div className="display page-head__title">Phòng tùy chỉnh</div>
          <div className="muted" style={{ fontSize: 13, marginTop: 2 }}>Mời bạn bè hoặc thêm bot · không tính ELO</div>
        </div>
        <RoomCode code={room.code} notify={notify} />
      </header>

      <div className="room">
        <div className="room__table-wrap">
          <div className="rule-tabs" role="group" aria-label="Luật chơi">
            {RULES.map((r) => (
              <button
                key={r.key}
                type="button"
                aria-pressed={r.key === room.mode}
                className={`rule-tab ${r.key === room.mode ? 'is-on' : ''}`}
                disabled={!available || !isHost}
                onClick={() => command('ROOM_MODE', { mode: r.key })}
              >
                <img className="rule-tab__art" src={LOBBY_MODES.find((m) => m.key === r.key)?.image} alt="" />
                <b>{r.label}<span className="rule-tab__check" aria-hidden="true"><IconCheck /></span></b>
              </button>
            ))}
          </div>

          <div className="room-table">
            <div className="room-table__felt"><span className="display">UNO</span></div>
            {SEAT_POS.map((pos, i) => {
              const occ = seats[i];
              const team = rule.teams?.[i];
              const isMe = occ?.userId === me.id;
              const mine = team === rule.teams?.[mySeat];
              const person = occ ? asPerson(occ) : null;
              const rel = team ? (mine ? 'is-team' : 'is-enemy') : '';
              return (
                <div
                  key={pos}
                  className={`room-seat room-seat--${pos} ${occ ? '' : 'is-empty'} ${rel}`}
                >
                  {occ && !isMe && isHost && (
                    <button type="button" className="seat-remove" disabled={!available} onClick={() => command('ROOM_KICK', { seat: i })} aria-label="Bỏ khỏi ghế">
                      <IconClose size={14} />
                    </button>
                  )}
                  <Avatar person={person} size={56} />
                  <div className="room-seat__name">
                    {!occ ? 'Ô trống' : isMe ? `${person.name} (Bạn)` : person.name}
                  </div>
                  {occ && i === room.hostSeat && <span className="chip seat-chip seat-chip--host">Chủ phòng</span>}
                  {occ && !isMe && team && (
                    <span className={`chip seat-chip ${mine ? 'seat-chip--team' : 'seat-chip--enemy'}`}>
                      {mine ? 'Đồng đội' : 'Đối thủ'}
                    </span>
                  )}
                  {occ?.isBot && (
                    <select
                      className="seat-level"
                      style={{ '--c': levelOf(occ.botLevel).tint }}
                      value={occ.botLevel}
                      disabled={!isHost || !available}
                      onChange={(e) => command('ROOM_BOT', { seat: i, level: e.target.value })}
                      aria-label={`Độ khó ${occ.name}`}
                    >
                      {BOT_LEVELS.map((l) => (
                        <option key={l.key} value={l.key}>{l.label}</option>
                      ))}
                    </select>
                  )}
                  {!isMe && (
                    <div className="seat-actions">
                      <button type="button" className="btn btn--sm btn--ghost"
                        disabled={!available || (occ && !occ.isBot && !!sentSwap)} onClick={() => swapSeat(i, occ)}>
                        {!occ ? 'Ngồi đây' : sentSwap && sentSwap.userId === occ.userId ? `Đang chờ ${sentSwap.secondsLeft}s` : 'Đổi chỗ'}
                      </button>
                      {!occ && isHost && <button type="button" className="btn btn--sm btn--primary" disabled={!available}
                        onClick={() => command('ROOM_BOT', { seat: i, level: 'normal' })}>+ Bot</button>}
                    </div>
                  )}
                </div>
              );
            })}
          </div>

          {rule.teams && (
            <div className="room__legend">
              <span><i className="dot" style={{ background: 'var(--green)' }} /> Đội của bạn</span>
              <span><i className="dot" style={{ background: 'var(--red)' }} /> Đội đối thủ</span>
            </div>
          )}
        </div>

        <div className="room__side">
          <div className="panel room__box">
            <div className="section-title">BẠN BÈ · {friendList.filter((f) => f.online).length} ONLINE</div>
            <div className="friend-list">
              {friendList.map((f) => {
                const here = inRoom(f);
                return (
                  <div key={f.id} className={`friend ${f.online ? '' : 'is-offline'}`}>
                    <div className="friend__avatar">
                      <Avatar person={f} size={40} />
                      <span className={`friend__status ${f.online ? 'is-on' : ''}`} />
                    </div>
                    <div style={{ flexGrow: 1, minWidth: 0 }}>
                      <div style={{ fontWeight: 700, fontSize: 14 }}>{f.name}</div>
                      <div className="muted friend__sub">{f.status}</div>
                    </div>
                    <button
                      type="button"
                      className={`btn btn--sm ${here ? 'btn--outline' : 'btn--ghost'}`}
                      disabled={!available || !f.online || here || filled === 4 || isInvited(f.id)}
                      onClick={() => invite(f)}
                    >
                      {here ? 'Trong phòng' : isInvited(f.id) ? 'Đã mời' : 'Mời'}
                    </button>
                  </div>
                );
              })}
            </div>
          </div>

          <div style={{ flexGrow: 1 }} />

          {isHost && <button
            type="button"
            className="btn btn--primary btn--block"
            disabled={!available || filled < 4}
            onClick={() => command('ROOM_START')}
            title={filled < 4 ? 'Cần đủ 4 ghế' : undefined}
          >
            {filled < 4 ? `Bắt đầu (${filled}/4)` : 'Bắt đầu'}
          </button>}
        </div>
      </div>

      {incomingSwap && (
        <ConfirmPopup
          key={`${incomingSwap.userId}:${incomingSwap.receivedAt}`}
          title="Xin đổi chỗ"
          person={seatedPerson(incomingSwap.userId)}
          secondsLeft={incomingSwap.secondsLeft}
          disabled={connection !== 'connected'}
          onReply={(accept) => request('SEAT_SWAP_REPLY', { userId: incomingSwap.userId, accept })}
        >
          <b>{seatedPerson(incomingSwap.userId).name}</b> muốn đổi chỗ ngồi với bạn
        </ConfirmPopup>
      )}
      {showDeclined && (
        <div key={declinedSwap.receivedAt} className="menu-toast" role="status">
          {seatedPerson(declinedSwap.userId).name} đã từ chối đổi chỗ
        </div>
      )}
      {toast && !showDeclined && <div key={toast.id} className="menu-toast">{toast.text}</div>}
    </div>
  );
}
