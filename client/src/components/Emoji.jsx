// Tự vẽ emoji bằng SVG: WebKitGTK trên Ubuntu có thể rơi về font đơn sắc hoặc thiếu hình.
const line = { fill: 'none', stroke: '#5b2c06', strokeWidth: 2.4, strokeLinecap: 'round', strokeLinejoin: 'round' };

const Face = ({ rim = '#f2a01d', fill = '#ffd23f' }) => (
  <>
    <circle cx="18" cy="18" r="16.5" fill={rim} />
    <circle cx="18" cy="17" r="15.5" fill={fill} />
    <ellipse cx="12" cy="7.5" rx="6" ry="2.6" fill="#fff" opacity=".45" transform="rotate(-24 12 7.5)" />
  </>
);
const HappyEyes = () => <path d="M7.5 15.5q3-5 6 0M22.5 15.5q3-5 6 0" {...line} />;
const LaughMouth = () => (
  <>
    <path d="M8.5 19.5h19c0 6-4 10-9.5 10s-9.5-4-9.5-10z" fill="#6b1f12" />
    <path d="M9.5 19.5h17l-.8 3.2H10.3z" fill="#fff" />
    <path d="M12.6 27.4c1.4-2.2 9.4-2.2 10.8 0-1.4 1.4-3.2 2.1-5.4 2.1s-4-.7-5.4-2.1z" fill="#ff6b6b" />
  </>
);

const EMOJI = {
  '😅': (
    <>
      <Face /><HappyEyes /><LaughMouth />
      <path d="M29.5 1.5c3 4 4.5 6 4.5 8.2a4.4 4.4 0 01-8.8 0c0-2.2 1.4-4.2 4.3-8.2z" fill="#3fb4ff" stroke="#fff" strokeWidth="1" />
    </>
  ),
  '😂': (
    <>
      <Face /><HappyEyes /><LaughMouth />
      <path d="M8.5 16.5c.6 5-1 9-4.3 9A3.7 3.7 0 011 21.2c.4-2.7 3.7-4.5 7.5-4.7z" fill="#3fb4ff" />
      <path d="M27.5 16.5c-.6 5 1 9 4.3 9a3.7 3.7 0 003.2-4.3c-.4-2.7-3.7-4.5-7.5-4.7z" fill="#3fb4ff" />
    </>
  ),
  '😎': (
    <>
      <Face />
      <path d="M2.5 11.5h31v2.2l-2 .8c0 4.5-2 7-6 7s-6-2.5-6.3-6h-2.4c-.3 3.5-2.3 6-6.3 6s-6-2.5-6-7l-2-.8z" fill="#1d2338" />
      <path d="M7.5 14l4 0-3 4.5zM22.5 14l4 0-3 4.5z" fill="#6fa8ff" />
      <path d="M11.5 25.5q7 4.5 13.5-1.5" {...line} />
    </>
  ),
  '😡': (
    <>
      <Face rim="#b81d12" fill="#f8492f" />
      <path d="M7 11.5l7 3.5M29 11.5l-7 3.5" {...line} stroke="#4d0d08" strokeWidth="2.8" />
      <circle cx="11.5" cy="17.8" r="2.3" fill="#4d0d08" /><circle cx="24.5" cy="17.8" r="2.3" fill="#4d0d08" />
      <path d="M11.5 27q6.5-6.5 13 0" {...line} stroke="#4d0d08" />
    </>
  ),
  '👍': (
    <>
      <rect x="2.5" y="16" width="8" height="16.5" rx="2.5" fill="#2f7df0" stroke="#1b52a8" strokeWidth="1.5" />
      <path
        d="M11.5 17.5c3.5-2 5.3-6 5.8-11.5.2-2.5 1.5-3.7 3.2-3.5 3.5.4 4.2 5.5 2.3 11.5H31a3 3 0 011.3 5.7 3 3 0 01-.6 5 3 3 0 01-1.5 4.6 2.9 2.9 0 01-2.7 3.7H18c-2.8 0-4.5-.8-6.5-2z"
        fill="#ffd23f" stroke="#d98a12" strokeWidth="1.7" strokeLinejoin="round"
      />
      <path d="M26 19.7h6M25.5 24.7h6M25 29.3h5" fill="none" stroke="#d98a12" strokeWidth="1.5" strokeLinecap="round" />
    </>
  ),
};
const SPLIT = new RegExp(`(${Object.keys(EMOJI).join('|')})`, 'u');

export const isEmoji = (text) => text in EMOJI;

/** Chữ có lẫn emoji: phần emoji được thay bằng hình màu. */
export default function EmojiText({ text }) {
  return text.split(SPLIT).map((part, i) => (isEmoji(part)
    ? <svg key={i} className="emoji" viewBox="0 0 36 36" role="img" aria-label={part}>{EMOJI[part]}</svg>
    : part));
}
