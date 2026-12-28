import Modal from './Modal.jsx';
import { useSession } from '../net/session';

/** Báo khi bị mời ra. Trang phòng đã tự về sảnh vì không còn dữ liệu phòng. */
export default function KickedPopup() {
  const { kicked, receive } = useSession();
  if (!kicked) return null;
  const close = () => receive('KICKED_SEEN');
  return (
    <Modal open onClose={close} label="Bạn đã bị mời ra khỏi phòng" className="confirm-popup">
      <h2 className="display confirm-popup__title">Bạn đã bị mời ra khỏi phòng</h2>
      <p className="confirm-popup__text">Chủ phòng đã mời bạn ra.</p>
      <button type="button" className="btn btn--primary btn--block" onClick={close}>Đã hiểu</button>
    </Modal>
  );
}
