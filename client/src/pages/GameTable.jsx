import { useEffect, useRef, useState } from 'react';
import { Link, useNavigate } from 'react-router-dom';
import { IconLogout, IconSmile } from '../components/Icons.jsx';
import UnoCard from '../components/card/UnoCard.jsx';
import TableBackground from '../components/game/TableBackground.jsx';
import PlayerBadge from '../components/game/PlayerBadge.jsx';
import Fan from '../components/game/Fan.jsx';
import DrawFlight from '../components/game/DrawFlight.jsx';
import CenterTable from '../components/game/CenterTable.jsx';
import MyHand from '../components/game/MyHand.jsx';
import UnoButton from '../components/game/UnoButton.jsx';
import ColorPicker from '../components/game/ColorPicker.jsx';
import QuickChat from '../components/game/QuickChat.jsx';
import MatchClock from '../components/game/MatchClock.jsx';
import MatchMenu from '../components/game/MatchMenu.jsx';
import DraftSelection, { DraftTray } from '../components/game/DraftSelection.jsx';
import { COLORS, MODES, SEATS } from '../game/constants';
import { useSession } from '../net/session';
import { useRemoteGame } from '../net/useRemoteGame';
import '../components/game/game.css';

// Hết ván -> chờ chút cho người chơi thấy lá cuối rồi sang trang tổng kết
const RESULT_DELAY_MS = 1500;

function GameScreen() {
  const game = useRemoteGame();
  const cfg = MODES[game.mode];
  const navigate = useNavigate();
  const { state, me, isMyTurn, canAct, playableIds, canSayUno, turnKey, actions, error, result } = game;
  const [menuOpen, setMenuOpen] = useState(false);
  const [chatOpen, setChatOpen] = useState(false);

  const current = state.players[state.turn];

  // Chỉ báo người vừa rời, không báo lại người đã rời từ trước khi mình vào lại bàn
  const [leaveNotice, setLeaveNotice] = useState('');
  const seenLeft = useRef(null);
  const leftSeats = state.players.filter((p) => p.left).map((p) => p.seat).join();
  useEffect(() => {
    const left = state.players.filter((p) => p.left);
    const fresh = left.filter((p) => seenLeft.current && !seenLeft.current.includes(p.seat));
    seenLeft.current = left.map((p) => p.seat);
    if (fresh.length) setLeaveNotice(`${fresh.map((p) => p.name).join(', ')} đã rời trận và bị xử thua · ${state.winner ? 'Không còn đối thủ, bạn thắng' : 'Bot chơi thay'}`);
  }, [leftSeats]);

  useEffect(() => {
    if (result?.matchId !== game.matchId) return undefined;
    const t = setTimeout(() => navigate('/result', { replace: true }), RESULT_DELAY_MS);
    return () => clearTimeout(t);
  }, [result, game.matchId, navigate]);

  const relationOf = (p) => {
    if (!cfg.teams || p.isHuman) return null;
    return p.team === me.team ? { kind: 'team', label: 'Đồng đội' } : { kind: 'enemy', label: 'Đối thủ' };
  };
  const toneOf = (p, pos) => {
    if (cfg.teams) return p.team === me.team ? 'blue' : 'orange';
    return pos === 'top' ? 'orange' : 'blue';
  };

  return (
    <div className={`table ${state.draft ? 'is-drafting' : ''}`}>
      <TableBackground />

      {/* HUD */}
      <MatchClock mode={cfg.label} receivedAt={state.receivedAt} durationMs={state.durationMs}
        drafting={!!state.draft} stopped={!!state.winner} />
      <div className="hud-actions">
        <button type="button" className="hud-btn" onClick={() => setMenuOpen(true)} aria-label="Rời trận">
          <IconLogout size={28} />
        </button>
      </div>

      {/* Người chơi khác */}
      {state.players.slice(1).map((p, k) => {
        const idx = k + 1;
        const pos = SEATS[idx];
        const faceUp = p.handVisible;
        return (
          <div key={p.id} className={`seat seat--${pos}`}>
            <PlayerBadge
              player={p}
              isTurn={state.turn === idx && !state.winner}
              drafting={!!state.draft}
              turnKey={turnKey}
              turnDeadline={state.localDeadline}
              tone={toneOf(p, pos)}
              relation={relationOf(p)}
              bubble={state.bubbles[p.id]}
              bubbleSide={pos === 'top' ? 'left' : 'top'}
              size={pos === 'top' ? 88 : 92}
              arrowSide={pos === 'top' ? 'left' : 'top'}
            />
            {state.draft ? <DraftTray player={p} active={state.turn === idx} /> : <div className={`seat__hand seat__hand--${pos}`} data-draw-seat={idx}>
              <div className="fan-wrap">
                <Fan
                  cards={p.hand}
                  faceUp={faceUp}
                  cardWidth={faceUp ? 66 : pos === 'top' ? 62 : 64}
                  step={faceUp ? 30 : 24}
                  maxLength={pos === 'top' ? 340 : 270}
                />
              </div>
            </div>}
          </div>
        );
      })}

      {/* Giữa bàn */}
      {!state.draft && <CenterTable
        discard={state.discard}
        currentColor={state.currentColor}
        direction={state.direction}
        deckCount={state.drawCount}
        canDraw={isMyTurn && canAct && !state.hasDrawn && !state.pendingWild}
        needsDraw={playableIds.size === 0}
        onDraw={actions.draw}
        turnSeat={state.winner ? null : SEATS[state.turn]}
      />}

      {leaveNotice && <div key={leaveNotice} className="toast toast--leave" role="status">{leaveNotice}</div>}
      {error && <div className="toast" role="status">{error}</div>}

      <div className="hand-bar">
        {!state.draft && !state.winner && (
          <div className={`turn-pill ${isMyTurn ? 'is-mine' : ''}`} role="status">
            <span className="turn-pill__dot" />
            {isMyTurn
              ? state.hasDrawn
                ? 'Đánh lá vừa rút hoặc bỏ lượt'
                : playableIds.size
                  ? `Lượt của bạn · ${playableIds.size} lá đánh được`
                  : 'Không có lá đánh được · Hãy rút bài'
              : `Lượt của ${current.name}`}
          </div>
        )}
        {isMyTurn && state.hasDrawn && (
          <button type="button" className="btn btn--ghost btn--sm pass-btn" disabled={!canAct} onClick={actions.pass}>
            Bỏ lượt
          </button>
        )}
      </div>

      {!state.draft && <DrawFlight players={state.players} />}
      <div className="hand-area" data-draw-seat={0}>
        {/* Khu vực của bạn — avatar bám sát mép trái bài trên tay */}
        <div className="me">
          <div className="me__tools">
            <button type="button" className="emoji-btn" onClick={() => setChatOpen((v) => !v)} aria-label="Chat nhanh">
              <IconSmile size={30} />
              <span>chat</span>
            </button>
            {chatOpen && <QuickChat onSend={actions.chat} onClose={() => setChatOpen(false)} />}
          </div>
          <PlayerBadge
            player={me}
            isTurn={isMyTurn}
            drafting={!!state.draft}
            turnKey={turnKey}
            turnDeadline={state.localDeadline}
            tone="gold"
            bubble={state.bubbles[me.id]}
            bubbleSide="top-end"
            size={96}
          />
        </div>
        <MyHand
          cards={me.hand}
          playableIds={playableIds}
          isMyTurn={isMyTurn && canAct && !state.draft && !state.pendingWild}
          drawnCardId={state.drawnCardId}
          onPlay={actions.play}
        />
      </div>

      {!state.draft && <UnoButton
          active={canSayUno}
          calls={me.unoCalls ?? 0}
          onClick={actions.sayUno}
        />}
      {state.draft && <DraftSelection state={state} onPick={actions.draftPick}
        hidden={menuOpen} canAct={canAct} />}

      {/* Hộp thoại */}
      <ColorPicker
        open={!!state.pendingWild}
        onPick={actions.chooseColor}
        onCancel={actions.cancelWild}
      />
      <MatchMenu
        open={menuOpen}
        onClose={() => setMenuOpen(false)}
        onLeave={async () => {
          if (state.winner) navigate('/lobby');
          else if (await actions.leave()) {
            navigate('/lobby', { state: { notice: 'Bạn đã rời trận và bị xử thua.' } });
          }
        }}
      />
    </div>
  );
}

const WAIT_TEXT = {
  unavailable: ['Chưa mở UNO Desktop', 'Mở UNO Desktop để chơi online.'],
  reconnecting: ['Đang kết nối lại', 'Bạn sẽ trở lại bàn ngay khi có mạng, nếu ván chưa kết thúc.'],
  disconnected: ['Đã mất kết nối', 'Không liên lạc được với máy chủ.'],
};
const WAIT_DEFAULT = ['Đang vào bàn', 'Đang chờ trạng thái trận từ máy chủ.'];

function GameWait({ connection }) {
  const [title, text] = WAIT_TEXT[connection] ?? WAIT_DEFAULT;
  const stopped = connection === 'unavailable' || connection === 'disconnected';
  return (
    <div className="table">
      <TableBackground />
      <div className="game-wait">
        <div className={`game-wait__cards ${stopped ? 'is-stopped' : ''}`} aria-hidden="true">
          {COLORS.map((color, i) => (
            <div key={color} style={{ '--i': i }}><UnoCard card={{ color, value: '1' }} width={92} /></div>
          ))}
        </div>
        <div role="status">
          <h1 className="game-wait__title display">{title}</h1>
          <p className="game-wait__text">{text}</p>
        </div>
        {connection === 'connected' && <Link className="btn btn--primary" to="/lobby">Về sảnh</Link>}
      </div>
    </div>
  );
}

export default function GameTable() {
  const { game, connection } = useSession();
  if (!game) return <GameWait connection={connection} />;
  return <GameScreen key={game.matchId} />;
}
