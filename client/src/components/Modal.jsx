import { useEffect, useRef } from 'react';

// Chỉ hộp thoại mở sau cùng được giữ focus, nếu không hai hộp thoại sẽ giành focus của nhau.
const openBoxes = [];

/** focusBox: focus vào khung thay vì nút đầu tiên, để phím đang gõ dở không bấm nhầm nút. */
export default function Modal({ open, onClose, children, className = '', label, focusBox = false }) {
  const boxRef = useRef(null);
  const closeRef = useRef(onClose);
  closeRef.current = onClose;

  useEffect(() => {
    if (!open) return undefined;
    const previous = document.activeElement;
    const box = boxRef.current;
    const focusable = () => [...box.querySelectorAll('button, input, select, textarea, a[href], [tabindex]')]
      .filter((el) => !el.disabled && el.tabIndex >= 0 && el.getClientRects().length);
    const focusFirst = () => (focusable()[0] ?? box).focus();
    openBoxes.push(box);
    const onTop = () => openBoxes.at(-1) === box;
    if (focusBox) box.focus();
    else focusFirst();
    const onKey = (e) => {
      if (!onTop()) return;
      if (e.key === 'Escape') {
        e.preventDefault();
        closeRef.current?.();
      }
      if (e.key !== 'Tab') return;
      const items = focusable();
      const next = e.shiftKey ? items.at(-1) : items[0];
      const edge = e.shiftKey ? items[0] : items.at(-1);
      if (!items.length || document.activeElement === edge || document.activeElement === box) {
        e.preventDefault();
        (next ?? box).focus();
      }
    };
    const onFocus = (e) => { if (onTop() && !box.contains(e.target)) focusFirst(); };
    document.addEventListener('keydown', onKey);
    document.addEventListener('focusin', onFocus);
    return () => {
      openBoxes.splice(openBoxes.indexOf(box), 1);
      document.removeEventListener('keydown', onKey);
      document.removeEventListener('focusin', onFocus);
      if (previous?.isConnected) previous.focus();
    };
  }, [open, focusBox]);

  return (
    <div className="modal" data-open={open} aria-hidden={!open} inert={open ? undefined : ''} onMouseDown={(e) => e.target === e.currentTarget && onClose?.()}>
      <div ref={boxRef} tabIndex={-1} className={`modal__box ${className}`} role="dialog" aria-modal="true" aria-label={label}>
        {children}
      </div>
    </div>
  );
}
