import { useEffect, useRef, useState } from 'react';
import { useNavigate, useParams } from 'react-router-dom';
import Avatar from '../components/Avatar.jsx';
import MenuBackground from '../components/MenuBackground.jsx';
import { IconBack } from '../components/Icons.jsx';
import { fmt } from '../components/game/MatchClock.jsx';
import { asPerson, useSocial } from '../context/SocialContext.jsx';
import { useSession } from '../net/session';
import useNow from '../hooks/useNow';
import useRoomEntry from '../hooks/useRoomEntry';
import { MODES } from '../game/constants';
import './pages.css';

// Khớp với QUEUE_RANGE_STEP, QUEUE_RANGE_STEP_MS và QUEUE_ANYONE_MS trong server/lobby/queue.h.
const RANGE_STEP = 50;
const STEP_SECONDS = 5;
const ANYONE_SECONDS = 30;
const RING_RADIUS = 96;
const RING_LENGTH = 2 * Math.PI * RING_RADIUS;

function searchHint({ elo, range }, waited) {
  if (range == null) return 'Đang tìm mọi mức ELO';
  const current = `Tìm ELO ${Math.max(0, elo - range)} – ${elo + range}`;
  const left = ANYONE_SECONDS - waited;
  if (left <= STEP_SECONDS) return `${current} · Tìm mọi mức ELO sau ${Math.max(1, left)} giây`;
  return `${current} · Mở rộng thêm ${RANGE_STEP} ELO sau ${STEP_SECONDS - (waited % STEP_SECONDS)} giây`;
}

/** Một bên của màn chờ. Ghế chưa biết là ai thì để trống. */
function Side({ title, people, seats, rival, waiting, children }) {
  return (
    <section className={`mm__side ${rival ? 'mm__side--rival' : ''}`}>
      <h2>{title}</h2>
      <div className="mm__people">
        {Array.from({ length: seats }, (_, index) => {
          const person = people[index];
          return <div key={index} className="mm__person">
            <Avatar person={person} size={76} />
            <span>{person?.name ?? (waiting ? 'Đang tìm…' : 'Chưa có')}</span>
          </div>;
        })}
      </div>
      <div className="mm__elo">{children}</div>
    </section>
  );
}

export default function Matchmaking() {
  const { mode } = useParams();
  const cfg = MODES[mode] ?? MODES.classic;
  const navigate = useNavigate();
  const { me } = useSocial();
  const { queue, party, request, receive, connection } = useSession();
  const { createRoom } = useRoomEntry();
  const [pending, setPending] = useState(false);
  const [error, setError] = useState('');
  const waiting = queue?.mode === cfg.key && queue.active === true;
  const back = cfg.teams ? `/room/${cfg.key}` : '/lobby';
  const now = useNow(waiting ? Infinity : 0);
  const waited = waiting ? Math.max(0, Math.floor((now - queue.since) / 1000)) : 0;
  const mates = (waiting ? queue.players : [me]).map(asPerson);
  const elo = waiting ? queue.elo : me.elo;
  const others = waiting ? queue.waiting - mates.length : 0;
  const ownSeats = cfg.teams ? 2 : 1;

  // Đồng đội huỷ tìm trận thì mình cũng về lại phòng tổ đội.
  const wasWaiting = useRef(false);
  useEffect(() => {
    if (wasWaiting.current && !waiting && party && !queue?.matchId) navigate(back, { replace: true });
    wasWaiting.current = waiting;
  }, [waiting, party, queue, back, navigate]);

  const command = async (leave) => {
    if (pending) return;
    if (leave && !waiting) return navigate(back);
    setError('');
    setPending(true);
    try {
      if (leave) {
        await request('QUEUE_LEAVE');
        navigate(back);
      } else {
        const response = await request('QUEUE_JOIN', { mode: cfg.key });
        if (response.queue) receive('QUEUE_STATE', response.queue);
      }
    } catch (error) {
      setError(error.message);
    } finally {
      setPending(false);
    }
  };

  const playWithFriends = async () => {
    setError('');
    setPending(true);
    try {
      await createRoom(cfg.key);
    } catch (error) {
      setError(error.message);
      setPending(false);
    }
  };

  return (
    <div className="screen">
      <MenuBackground />
      <header className="page-head">
        <button type="button" className="icon-btn" disabled={pending} onClick={() => command(true)} aria-label="Quay lại"><IconBack /></button>
        <div className="display page-head__title">Ghép trận</div>
      </header>
      <div className="mm">
        <h1 className="display mm__title">{waiting ? `Đang tìm trận ${cfg.label}` : cfg.label}</h1>
        <div className="mm__versus">
          <Side title={cfg.teams ? 'Đội của bạn' : 'Bạn'} people={mates} seats={ownSeats} waiting={waiting}>
            {mates.length > 1 ? 'ELO trung bình' : 'ELO'} <b>{elo}</b>
          </Side>
          <div className="mm__clock">
            <svg viewBox="0 0 216 216" aria-hidden>
              <circle cx="108" cy="108" r={RING_RADIUS} />
              {waiting && <circle className="mm__progress" cx="108" cy="108" r={RING_RADIUS} strokeDasharray={RING_LENGTH}
                strokeDashoffset={RING_LENGTH * (1 - Math.min(waited / ANYONE_SECONDS, 1))} />}
            </svg>
            <div role="timer"><time>{fmt(waited)}</time><small>{waiting ? 'thời gian chờ' : 'sẵn sàng'}</small></div>
          </div>
          <Side title="Đối thủ" people={[]} seats={4 - ownSeats} rival waiting={waiting}>
            {waiting && (others > 0 ? `${others} người khác đang chờ` : 'Chưa có ai khác đang chờ')}
          </Side>
        </div>
        {waiting && <p className="mm__hint">{searchHint(queue, waited)}</p>}
        {error && <p className="mm__hint" role="alert">{error}</p>}
        <button type="button" disabled={pending || connection !== 'connected'}
          className={`btn btn--${waiting ? 'danger' : 'primary'}`} onClick={() => command(waiting)}>
          {waiting ? 'Huỷ tìm trận' : 'Tìm trận'}
        </button>
        {!waiting && !cfg.teams && <>
          <button type="button" className="btn btn--ghost" disabled={pending || connection !== 'connected'}
            onClick={playWithFriends}>Tạo phòng có mã</button>
          <p className="muted">Phòng có mã để chơi với bạn bè, không tính ELO</p>
        </>}
      </div>
    </div>
  );
}
