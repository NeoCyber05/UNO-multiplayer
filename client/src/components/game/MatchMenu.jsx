import Modal from '../Modal.jsx';
import { IconClose } from '../Icons.jsx';

export default function MatchMenu({ open, onClose, onLeave }) {
  return (
    <Modal open={open} onClose={onClose} className="settings" label="Rời trận">
      <div className="settings__head">
        <div className="display settings__title">Rời trận?</div>
        <button type="button" className="icon-btn" onClick={onClose} aria-label="Đóng"><IconClose /></button>
      </div>
      <div className="settings__rules">
        Rời trận là <b>thua ngay</b> và không vào lại được, trận xếp hạng còn bị trừ ELO. Bot sẽ đánh
        thay bạn, còn nếu mọi đối thủ đều rời thì người ở lại thắng luôn. Nếu chỉ mất mạng, bạn vẫn
        giữ ghế và được vào lại.
      </div>
      <div className="settings__rules">
        <b>Luật nhanh:</b> đánh lá cùng màu hoặc cùng số/ký hiệu. Không có lá phù hợp thì rút 1 lá.
        Bấm <b>Hô UNO</b> trước khi đánh xuống còn một lá. Quên hô sẽ rút phạt hai lá ngay.
      </div>
      <div className="settings__actions">
        <button type="button" className="btn btn--danger" onClick={onLeave}>Rời trận</button>
        <button type="button" className="btn btn--primary" onClick={onClose}>Chơi tiếp</button>
      </div>
    </Modal>
  );
}
