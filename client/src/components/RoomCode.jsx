import { IconCopy } from './Icons.jsx';

/** Nút hiện mã phòng ở đầu trang, bấm để sao chép. */
export default function RoomCode({ code, notify }) {
  const copy = async () => {
    try {
      await navigator.clipboard.writeText(code);
      notify('Đã sao chép mã phòng');
    } catch {
      notify(`Mã phòng: ${code}`);
    }
  };
  return (
    <button type="button" className="room-code" onClick={copy} aria-label="Sao chép mã phòng">
      <span className="room-code__label">MÃ PHÒNG</span>
      <b className="display">{code}</b>
      <IconCopy />
    </button>
  );
}
