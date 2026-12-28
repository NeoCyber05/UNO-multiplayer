import { QUICK_CHAT } from '../../data/mockData';
import EmojiText, { isEmoji } from '../Emoji.jsx';

export default function QuickChat({ onSend, onClose }) {
  return (
    <div className="qchat" role="menu">
      {QUICK_CHAT.map((t) => (
        <button
          key={t}
          type="button"
          role="menuitem"
          className={`qchat__item ${isEmoji(t) ? 'is-emoji' : ''}`}
          onClick={() => {
            onSend(t);
            onClose();
          }}
        >
          <EmojiText text={t} />
        </button>
      ))}
    </div>
  );
}
