import { useRef } from 'react';
import UnoCard from '../card/UnoCard.jsx';
import { COLOR_HEX, COLOR_LABEL } from '../../game/constants';

// 3 cung mũi tên quanh bàn (theo chiều kim đồng hồ), góc tính bằng độ
const R = 86;
const ARCS = [
  [-80, 10],
  [40, 130],
  [160, 250],
];
const pt = (deg, r = R) => {
  const a = (deg * Math.PI) / 180;
  return [100 + r * Math.cos(a), 100 + r * Math.sin(a)];
};
const ARROWS = ARCS.map(([from, to]) => {
  const [x1, y1] = pt(from);
  const [x2, y2] = pt(to);
  // Đầu mũi tên: đỉnh nhô về phía trước theo tiếp tuyến, đáy rộng theo bán kính
  const tip = pt(to + 9);
  const outer = pt(to, R + 11);
  const inner = pt(to, R - 11);
  return {
    arc: `M${x1} ${y1} A${R} ${R} 0 0 1 ${x2} ${y2}`,
    head: `M${outer.join(' ')} L${tip.join(' ')} L${inner.join(' ')} Z`,
  };
});

function DirectionRing({ direction }) {
  // Đếm số lần đổi chiều để phát lại hiệu ứng lật (không chạy lúc mới vào bàn)
  const prev = useRef(direction);
  const flips = useRef(0);
  if (prev.current !== direction) {
    prev.current = direction;
    flips.current += 1;
  }
  return (
    <div className={`dir-ring ${direction === 1 ? '' : 'is-ccw'}`}>
      <div key={flips.current} className={`dir-ring__flip ${flips.current ? 'is-flipping' : ''}`}>
        <svg viewBox="0 0 200 200" className="dir-ring__svg">
          {ARROWS.map((a) => (
            <g key={a.arc}>
              <path d={a.arc} />
              <path d={a.head} className="dir-ring__head" />
            </g>
          ))}
        </svg>
      </div>
    </div>
  );
}

const FX_TEXT = { skip: 'MẤT LƯỢT', reverse: 'ĐẢO CHIỀU', draw2: '+2', wild4: '+4', wild: '' };

/** Hiệu ứng nổ giữa bàn khi lá chức năng vừa được đánh. */
function ActionFx({ card, color, direction }) {
  const first = useRef(card?.id);
  if (!card || card.id === first.current || !(card.value in FX_TEXT)) return null;
  const isWild = card.value === 'wild' || card.value === 'wild4';
  return (
    <div key={card.id} className={`afx afx--${card.value}`} style={{ '--c': COLOR_HEX[color] }} aria-hidden="true">
      <span className="afx__ring" />
      <span className="afx__ring afx__ring--2" />
      {/* Đổi màu: bánh xe 4 màu, màu được chọn loang ra phủ kín từ tâm */}
      {isWild && (
        <span className="afx__swatch">
          <span className="afx__swatch-fill" />
        </span>
      )}
      {card.value === 'reverse' && (
        // Vòng mũi tên quay theo chiều MỚI để người chơi thấy lượt sẽ đi hướng nào
        <svg viewBox="0 0 200 200" className={`afx__arrow ${direction === 1 ? '' : 'is-ccw'}`}>
          {ARROWS.map((a) => (
            <g key={a.arc}>
              <path d={a.arc} />
              <path d={a.head} className="dir-ring__head" />
            </g>
          ))}
        </svg>
      )}
      {FX_TEXT[card.value] && <span className="afx__text display">{FX_TEXT[card.value]}</span>}
    </div>
  );
}

// Góc (độ, 0 = sang phải, theo chiều kim đồng hồ) từ tâm bàn tới từng ghế
const SEAT_ANGLE = { right: 0, bottom: 90, left: 180, top: 270 };

/** Mũi tên quanh chồng bài, chỉ về người đang có lượt — luôn quay theo đường ngắn nhất. */
function TurnPointer({ seat }) {
  const angle = useRef(SEAT_ANGLE[seat] ?? 90);
  const target = SEAT_ANGLE[seat];
  if (target != null) {
    const diff = ((((target - angle.current) % 360) + 540) % 360) - 180;
    angle.current += diff;
  }
  if (target == null) return null;
  return (
    <div className="turn-pointer" style={{ '--a': `${angle.current}deg` }}>
      <span className="turn-pointer__tri" />
    </div>
  );
}

// Nơi lá bài bay ra khi từng ghế đánh, tính từ chồng đánh
const PLAY_FROM = { bottom: [-80, 330], left: [-560, 0], top: [-80, -330], right: [400, 0] };
const tiltOf = (card) => (Number.parseInt(card.id.slice(1), 10) * 7) % 13 - 6;

/** Khu vực giữa bàn: chồng rút, chồng đánh, vòng chiều đi, màu hiện tại. */
export default function CenterTable({ discard, currentColor, direction, deckCount, canDraw, needsDraw, onDraw, turnSeat }) {
  const top = discard[discard.length - 1];
  // Lá trên cùng đổi nghĩa là người có lượt trước đó vừa đánh; giữ lá cũ nằm dưới khi lá mới bay vào
  const last = useRef({ top, seat: turnSeat, from: 'bottom', under: null });
  if (last.current.top.id !== top.id) {
    last.current = { top, seat: turnSeat, from: last.current.seat ?? 'bottom', under: last.current.top };
  }
  if (turnSeat) last.current.seat = turnSeat;
  const [fromX, fromY] = PLAY_FROM[last.current.from];
  const visible = last.current.under ? [last.current.under, top] : [top];
  const colorHex = COLOR_HEX[currentColor];
  const mustDraw = canDraw && needsDraw;

  return (
    <div className="center" style={{ '--cur': colorHex }}>
      <div className="center__glow" />
      <DirectionRing direction={direction} />
      <TurnPointer seat={turnSeat} />

      <div className="center__piles">
        <button
          type="button"
          className={`deck ${mustDraw ? 'needs-draw' : ''}`}
          onClick={onDraw}
          disabled={!canDraw}
          aria-label="Rút bài"
        >
          <UnoCard faceDown width={104} className="deck__c deck__c--3" />
          <UnoCard faceDown width={104} className="deck__c deck__c--2" />
          <UnoCard faceDown width={104} className="deck__c deck__c--1" />
          {mustDraw && (
            <span className="turn-arrow turn-arrow--top deck__arrow" aria-hidden="true">
              <span className="turn-arrow__tag">RÚT BÀI</span>
              <span className="turn-arrow__tri" />
            </span>
          )}
          <span className="deck__label">{canDraw && !mustDraw ? 'Rút bài' : `${deckCount} lá`}</span>
        </button>

        <div className="discard">
          {visible.map((card, i) => {
            const isTop = i === visible.length - 1;
            return (
              <div
                key={card.id}
                className={`discard__card ${isTop ? 'is-top' : ''}`}
                style={{ '--tilt': `${tiltOf(card)}deg`, '--from-x': `${fromX}px`, '--from-y': `${fromY}px` }}
              >
                <UnoCard card={card} width={112} />
              </div>
            );
          })}
          <div className="center__color">
            <span className="dot" style={{ background: colorHex, width: 12, height: 12 }} />
            {COLOR_LABEL[currentColor]}
          </div>
        </div>
      </div>
      <ActionFx card={top} color={currentColor} direction={direction} />
    </div>
  );
}
