import { useCallback, useEffect, useState } from 'react';

const KEY = 'uno.settings';

export const DEFAULT_SETTINGS = {
  autoSort: true,
  highlightPlayable: true,
  confirmWild: false,
  animSpeed: 'normal', // 'slow' | 'normal' | 'fast'
  language: 'vi',
  friendInvites: true,
  showOnline: true,
};

export function loadSettings() {
  try {
    const saved = JSON.parse(localStorage.getItem(KEY) || '{}');
    return Object.fromEntries(
      Object.entries(DEFAULT_SETTINGS).map(([key, value]) => [key, saved?.[key] ?? value]),
    );
  } catch {
    return DEFAULT_SETTINGS;
  }
}

/** Cài đặt người chơi, lưu localStorage. Sau này đồng bộ lên server theo tài khoản. */
export default function useSettings() {
  const [settings, setSettings] = useState(loadSettings);

  useEffect(() => {
    localStorage.setItem(KEY, JSON.stringify(settings));
  }, [settings]);

  const set = useCallback((key, value) => setSettings((s) => ({ ...s, [key]: value })), []);
  const reset = useCallback(() => setSettings(DEFAULT_SETTINGS), []);

  return { settings, set, reset };
}
