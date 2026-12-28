import { useEffect, useState } from 'react';
import { Navigate, useNavigate, useParams } from 'react-router-dom';
import Avatar from '../components/Avatar.jsx';
import MenuBackground from '../components/MenuBackground.jsx';
import RoomCode from '../components/RoomCode.jsx';
import { IconBack, IconClose, IconPlay } from '../components/Icons.jsx';
import { useSession } from '../net/session';
import { asPerson, useSocial } from '../context/SocialContext.jsx';
import useInvites from '../hooks/useInvites';
import { MODES, SEATS } from '../game/constants';
import './pages.css';

const HINT = {
  '2v2': 'Đồng đội ngồi đối diện — bài của nhau luôn hiện ra với bạn',
  side: 'Đồng đội ngồi ngay bên trái bạn — hai người nhìn thấy bài của nhau',
};

/** Phòng tổ đội 2 vs 2 / Side to Side: mời 1 bạn làm đồng đội rồi đi ghép trận tìm đối thủ. */
export default function TeamRoom() {
  const { mode } = useParams();
  const { party, room } = useSession();
  // Rời tổ đội, bị mời ra hay mất kết nối đều làm mất dữ liệu tổ đội.
  if (party?.mode === mode) return <Room key={mode} mode={mode} party={party} />;
  return <Navigate to={room ? '/custom' : '/lobby'} replace />;
}

function Room({ mode, party }) {
  const cfg = MODES[mode];
  const navigate = useNavigate();
  const { me, friends } = useSocial();
  const { request, receive, connection, queue } = useSession();
  const { isInvited } = useInvites();
  const [pending, setPending] = useState(false);
  const [toast, setToast] = useState(null);
  const mate = party.members.find((member) => member.userId !== me.id);
  const teammate = mate && asPerson(mate);
  const isLeader = party.leaderId === me.id;
  const connected = connection === 'connected';
  // Một người bấm tìm trận thì cả hai cùng sang màn chờ.
  const searching = queue?.active === true && queue.mode === mode;
  useEffect(() => {
    if (searching) navigate(`/matchmaking/${mode}`);
  }, [searching, mode, navigate]);
  const notify = (text) => setToast({ id: Date.now(), text });
  const list = friends.filter((friend) => !friend.pending)
    .sort((a, b) => Number(b.online) - Number(a.online));
  const onlineCount = list.filter((friend) => friend.online).length;

  const command = async (type, payload) => {
    if (!connected || pending) return false;
    setPending(true);
    try {
      const response = await request(type, payload);
      if (type === 'QUEUE_JOIN') {
        if (response?.queue) receive('QUEUE_STATE', response.queue);
      } else if (type === 'INVITE_SEND') {
        notify('Đã gửi lời mời tổ đội');
      }
      return true;
    } catch (error) {
      notify(error.message);
      return false;
    } finally {
      setPending(false);
    }
  };

  const seatOf = (i) => {
    if (i === 0) return { kind: 'me', person: me };
    if (i === cfg.teammateSeat) return { kind: 'mate', person: teammate };
    return { kind: 'enemy', person: null };
  };

  const friendButton = (friend) => {
    if (!friend.online) return null;
    if (teammate?.id === friend.id) {
      return <button type="button" className="btn btn--sm btn--outline" disabled>Trong phòng</button>;
    }
    return <button type="button" className="btn btn--sm btn--ghost"
      disabled={!!teammate || !connected || pending || isInvited(friend.id)}
      onClick={() => command('INVITE_SEND', { userId: friend.id, kind: 'party', mode })}>
      {isInvited(friend.id) ? 'Đã mời' : 'Mời'}
    </button>;
  };

  return (
    <div className="screen">
      <MenuBackground />

      <header className="page-head">
        <button type="button" className="icon-btn" disabled={pending || !connected} onClick={() => command('PARTY_LEAVE')} aria-label="Quay lại">
          <IconBack />
        </button>
        <div style={{ flexGrow: 1 }}>
          <div className="display page-head__title">Phòng chờ · {cfg.label}</div>
          <div className="muted" style={{ fontSize: 13, marginTop: 2 }}>{HINT[mode]}</div>
        </div>
        <RoomCode code={party.code} notify={notify} />
      </header>

      <div className="room">
        <div className="room__table-wrap">
          <div className="room-table">
            <div className="room-table__felt"><span className="display">UNO</span></div>
            {SEATS.map((pos, i) => {
              const seat = seatOf(i);
              const { person } = seat;
              const rel = seat.kind === 'enemy' ? 'is-enemy' : 'is-team';
              return (
                <div key={pos} className={`room-seat room-seat--${pos} ${person ? '' : 'is-empty'} ${rel}`}>
                  {seat.kind === 'mate' && person && isLeader && (
                    <button type="button" className="seat-remove" onClick={() => command('PARTY_KICK')} disabled={pending || !connected} aria-label="Mời đồng đội ra">
                      <IconClose size={14} />
                    </button>
                  )}
                  <Avatar person={person} size={56} />
                  <div className="room-seat__name">
                    {seat.kind === 'me' && `${person.name} (Bạn)`}
                    {seat.kind === 'mate' && (person ? person.name : 'Ghế đồng đội')}
                    {seat.kind === 'enemy' && 'Ghép trận sẽ tìm'}
                  </div>
                  {seat.kind === 'me' && isLeader && <span className="chip seat-chip seat-chip--host">Chủ phòng</span>}
                  {seat.kind === 'mate' && (
                    <span className="chip seat-chip seat-chip--team">{person ? 'Đồng đội' : 'Mời bạn bè →'}</span>
                  )}
                  {seat.kind === 'enemy' && <span className="chip seat-chip seat-chip--enemy">Đối thủ</span>}
                </div>
              );
            })}
          </div>

          <div className="room__legend">
            <span><i className="dot" style={{ background: 'var(--green)' }} /> Đội của bạn</span>
            <span><i className="dot" style={{ background: 'var(--red)' }} /> Đội đối thủ</span>
          </div>
        </div>

        <div className="room__side">
          <div className="panel room__box">
            <div className="section-title">BẠN BÈ · {onlineCount} ONLINE</div>
            <div className="friend-list team-friends">
              {list.map((f) => (
                <div key={f.id} className={`friend ${f.online ? '' : 'is-offline'}`}>
                  <div className="friend__avatar">
                    <Avatar person={f} size={40} />
                    <span className={`friend__status ${f.online ? 'is-on' : ''}`} />
                  </div>
                  <div style={{ flexGrow: 1, minWidth: 0 }}>
                    <div style={{ fontWeight: 700, fontSize: 14 }}>{f.name}</div>
                    <div className="muted friend__sub">{f.online ? f.status : f.status || 'Offline'}</div>
                  </div>
                  {friendButton(f)}
                </div>
              ))}
            </div>
          </div>

          <div style={{ flexGrow: 1 }} />

          <div className="muted" style={{ fontSize: 13, textAlign: 'center' }}>
            {teammate ? `Đi cùng ${teammate.name} · ghép trận tìm 2 đối thủ` : 'Chưa có đồng đội · ghép trận sẽ tìm ngẫu nhiên'}
          </div>
          <button
            type="button"
            className="btn btn--primary btn--block"
            disabled={!isLeader || pending || !connected}
            onClick={() => command('QUEUE_JOIN', { mode })}
          >
            <IconPlay /> Tìm trận
          </button>
        </div>
      </div>

      {toast && <div key={toast.id} className="menu-toast">{toast.text}</div>}
    </div>
  );
}
