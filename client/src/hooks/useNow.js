import { useEffect, useState } from 'react';

/** Giờ performance.now, cập nhật mỗi giây cho đến mốc until để hiện đếm ngược. */
export default function useNow(until) {
  const [now, setNow] = useState(() => performance.now());
  useEffect(() => {
    const tick = () => {
      const time = performance.now();
      setNow(time);
      if (time >= until) clearInterval(timer);
    };
    const timer = setInterval(tick, 1000);
    tick();
    return () => clearInterval(timer);
  }, [until]);
  return now;
}
