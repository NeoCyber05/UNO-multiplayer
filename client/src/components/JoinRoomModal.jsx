import { useState } from 'react';
import Modal from './Modal.jsx';
import useRoomEntry from '../hooks/useRoomEntry';

/** Ô nhập mã, dùng được cho phòng tùy chỉnh và phòng tổ đội. */
export default function JoinRoomModal({ open, onClose }) {
  const { joinByCode } = useRoomEntry();
  const [code, setCode] = useState('');
  const [error, setError] = useState('');
  const [pending, setPending] = useState(false);

  const close = () => {
    setCode('');
    setError('');
    onClose();
  };
  const submit = async (event) => {
    event.preventDefault();
    if (pending) return;
    if (!/^[A-Z0-9]{6}$/.test(code)) return setError('Mã phòng cần 6 ký tự A–Z hoặc 0–9.');
    setPending(true);
    setError('');
    try {
      await joinByCode(code);
    } catch (failure) {
      setError(failure.code === 'NOT_FOUND' ? 'Không có phòng nào dùng mã này.' : failure.message);
      setPending(false);
    }
  };

  return (
    <Modal open={open} onClose={close} label="Nhập mã phòng">
      <form className="join-form" onSubmit={submit}>
        <div className="display" style={{ fontSize: 22, fontWeight: 600 }}>Nhập mã phòng</div>
        <input
          className={`input join-form__input ${error ? 'is-error' : ''}`}
          placeholder="VD: B7K2X9"
          maxLength={6}
          value={code}
          onChange={(e) => setCode(e.target.value.trim().toUpperCase())}
          aria-label="Mã phòng"
        />
        {error && <p className="join-form__error" role="alert">{error}</p>}
        <div style={{ display: 'flex', gap: 12 }}>
          <button type="button" className="btn btn--outline" style={{ flex: 1 }} onClick={close}>Huỷ</button>
          <button type="submit" className="btn btn--primary" style={{ flex: 1 }} disabled={pending}>Vào phòng</button>
        </div>
      </form>
    </Modal>
  );
}
