import { useState } from 'react';
import Avatar from '../Avatar.jsx';
import EmojiText, { isEmoji } from '../Emoji.jsx';
import { IconCards } from '../Icons.jsx';
import { TURN_SECONDS } from '../../game/constants';

function SpeechBubble({ text, side }) {
  return (
    <div className={`bubble bubble--${side} ${isEmoji(text) ? 'is-emoji' : ''}`}>
      <EmojiText text={text} />
    </div>
  );
}

/** Vòng giờ của một lượt. Phải đặt key theo lượt để mỗi lượt có vòng mới. */
function TurnTimer({ deadline }) {
  // Chỉ tính một lần: đổi delay khi animation đang chạy sẽ cộng thời gian đã trôi thêm lần nữa.
  const [delay] = useState(() => {
    const remaining = deadline == null
      ? TURN_SECONDS
      : Math.max(0, Math.min(TURN_SECONDS, (deadline - performance.now()) / 1000));
    return remaining - TURN_SECONDS;
  });
  return (
    <span className="pbadge__timer" style={{ '--turn-dur': `${TURN_SECONDS}s`, '--turn-delay': `${delay}s` }}>
      <i /><i />
    </span>
  );
}

/**
 * Avatar vuông + bảng tên + số lá + vòng đếm giờ lượt.
 * tone: 'blue' | 'orange' | 'gold' — màu bảng tên
 * bubbleSide: 'top' | 'top-end' | 'left' — phía hiện lời chat, chọn phía không có bài
 * arrowSide: 'top' | 'left' — phía đặt mũi tên báo lượt (mũi tên chỉ vào avatar)
 */
export default function PlayerBadge({
  player,
  isTurn,
  turnKey,
  tone = 'blue',
  relation,
  bubble,
  bubbleSide = 'top',
  size = 96,
  arrowSide = 'top',
  drafting = false,
  turnDeadline,
}) {
  const count = player.cardCount ?? player.hand.length;
  return (
    <div className={`pbadge ${isTurn ? 'is-turn' : ''}`}>
      <div className="pbadge__avatar" style={{ width: size, height: size }}>
        {isTurn && !drafting && <TurnTimer key={turnKey} deadline={turnDeadline} />}
        {isTurn && (
          <span className={`turn-arrow turn-arrow--${arrowSide}`} aria-hidden="true">
            <span className="turn-arrow__tag">{drafting ? 'CHỌN' : 'LƯỢT'}</span>
            <span className="turn-arrow__tri" />
          </span>
        )}
        <Avatar person={player} size={size} shape="square" />
        <span key={count} className="pbadge__count" title={`${count} lá`}>
          <IconCards size={15} />{count}
        </span>
        {count === 1 && <span className="pbadge__uno">UNO!</span>}
        {bubble && <SpeechBubble key={bubble.id} text={bubble.text} side={bubbleSide} />}
      </div>
      <div className={`pbadge__plate pbadge__plate--${tone}`}>{player.isHuman ? `${player.name} (Bạn)` : player.name}</div>
      {player.left && <div className="pbadge__rel pbadge__rel--left">Đã rời · Bot chơi</div>}
      {relation && <div className={`pbadge__rel pbadge__rel--${relation.kind}`}>{relation.label}</div>}
    </div>
  );
}
