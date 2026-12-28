import { useState } from 'react';
import Modal from './Modal.jsx';
import Avatar from './Avatar.jsx';

/** Pop-up giữa màn hình hỏi Từ chối / Chấp nhận, tự đóng khi hết giờ. onReply ném lỗi thì giữ lại và hiện lỗi. */
export default function ConfirmPopup({ title, person, children, secondsLeft, disabled, onReply }) {
  const [pending, setPending] = useState(false);
  const [error, setError] = useState('');

  const reply = async (accept) => {
    setPending(true);
    setError('');
    try {
      await onReply(accept);
    } catch (failure) {
      setError(failure.message);
      setPending(false);
    }
  };

  return (
    <Modal open focusBox label={title} className="confirm-popup">
      <h2 className="display confirm-popup__title">{title}</h2>
      <Avatar person={person} size={72} />
      <p className="confirm-popup__text">{children}</p>
      <p className="muted confirm-popup__time">Tự đóng sau {secondsLeft} giây</p>
      {error && <p className="confirm-popup__error" role="alert">{error}</p>}
      <div className="confirm-popup__actions">
        <button type="button" className="btn btn--outline" disabled={disabled || pending} onClick={() => reply(false)}>Từ chối</button>
        <button type="button" className="btn btn--primary" disabled={disabled || pending} onClick={() => reply(true)}>Chấp nhận</button>
      </div>
    </Modal>
  );
}
