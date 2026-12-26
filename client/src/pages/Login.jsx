import { useState } from 'react';
import UnoCard from '../components/card/UnoCard.jsx';
import { IconArrowRight, IconCards, IconTrophy, IconUsers } from '../components/Icons.jsx';
import { LOBBY_MODES } from '../data/lobbyModes';
import { ASSETS } from '../config/assets';
import { AVATARS } from '../data/avatars';
import { useSession } from '../net/session';
import { INVALID_DISPLAY_NAME, validDisplayName } from '../net/displayName';
import './pages.css';

const HERO_CARDS = [
  { card: { id: 'h1', color: 'blue', value: '5' }, x: 20, y: 46, r: -20 },
  { card: { id: 'h2', color: 'green', value: 'reverse' }, x: 122, y: 12, r: -7 },
  { card: { id: 'h3', color: 'red', value: 'draw2' }, x: 226, y: 12, r: 7 },
  { card: { id: 'h4', color: 'yellow', value: '7' }, x: 328, y: 46, r: 20 },
];

// Custom là phòng riêng, không phải một chế độ chơi.
const MODE_COUNT = LOBBY_MODES.filter((mode) => mode.key !== 'custom').length;

export default function Login() {
  const { request, connection } = useSession();
  const [email, setEmail] = useState('');
  const [pass, setPass] = useState('');
  const [error, setError] = useState('');
  const [registering, setRegistering] = useState(false);
  const [name, setName] = useState('');
  const [busy, setBusy] = useState(false);

  const switchTab = (toRegister) => {
    setRegistering(toRegister);
    setError('');
  };

  const submit = async (e) => {
    e.preventDefault();
    if (busy || connection !== 'connected') return;
    if (!/^\S+@\S+\.\S+$/.test(email)) return setError('Email không hợp lệ');
    if (pass.length < 6) return setError('Mật khẩu tối thiểu 6 ký tự');
    if (registering && !validDisplayName(name)) return setError(INVALID_DISPLAY_NAME);
    setError('');
    setBusy(true);
    const credentials = { email: email.trim().toLowerCase(), password: pass };
    try {
      if (registering) {
        await request('REGISTER', { ...credentials, name: name.trim(), avatar: AVATARS[0].key });
        setRegistering(false);
      }
      await request('LOGIN', credentials);
    } catch (error) {
      setError(error.code === 'UNAUTHENTICATED' ? 'Sai email hoặc mật khẩu' : error.message);
    } finally {
      setBusy(false);
    }
  };

  return (
    <div
      className="screen login"
      style={ASSETS.backgrounds.login ? { backgroundImage: `url(${ASSETS.backgrounds.login})` } : undefined}
    >
      <div className="login__rays" />
      <aside className="login__hero">
        <div className="login__cards">
          {HERO_CARDS.map((h, i) => (
            <div
              key={h.card.id}
              className="login__card"
              style={{ left: h.x, top: h.y, '--r': `${h.r}deg`, animationDelay: `${i * 0.12}s` }}
            >
              <UnoCard card={h.card} width={132} />
            </div>
          ))}
        </div>

        {ASSETS.logo ? (
          <img className="login__logo-img" src={ASSETS.logo} alt="UNO" />
        ) : (
          <div className="login__logo display">UNO</div>
        )}
        <div className="login__tagline">Bộ bài bạn bè, mọi lúc mọi nơi</div>

        <div className="login__stats">
          <div><IconUsers /><b className="display">4</b><span>Người mỗi bàn</span></div>
          <div><IconCards /><b className="display">{MODE_COUNT}</b><span>Chế độ chơi</span></div>
          <div><IconTrophy /><b className="display">ELO</b><span>Thử sức xếp hạng</span></div>
        </div>
      </aside>

      <main className="login__main">
        <form className="login__form" onSubmit={submit} noValidate>
          <h1 className="login__title">{registering ? 'Tạo tài khoản' : 'Chào mừng trở lại'}</h1>

          <div className="login__tabs">
            <button type="button" className={registering ? '' : 'is-on'} aria-pressed={!registering}
              disabled={busy} onClick={() => switchTab(false)}>Đăng nhập</button>
            <button type="button" className={registering ? 'is-on' : ''} aria-pressed={registering}
              disabled={busy} onClick={() => switchTab(true)}>Đăng ký</button>
          </div>

          {registering && <div>
            <label className="label" htmlFor="name">Tên hiển thị</label>
            <input id="name" className="input" value={name}
              onChange={(e) => setName(e.target.value)} autoComplete="nickname" />
          </div>}
          <div>
            <label className="label" htmlFor="email">Email</label>
            <input
              id="email"
              className={`input ${error && error.startsWith('Email') ? 'is-error' : ''}`}
              type="email"
              placeholder="ban@vidu.com"
              value={email}
              onChange={(e) => setEmail(e.target.value)}
              autoComplete="email"
            />
          </div>
          <div>
            <label className="label" htmlFor="pass">Mật khẩu</label>
            <input
              id="pass"
              className={`input ${error && error.startsWith('Mật') ? 'is-error' : ''}`}
              type="password"
              placeholder="••••••••"
              value={pass}
              onChange={(e) => setPass(e.target.value)}
              autoComplete={registering ? 'new-password' : 'current-password'}
            />
          </div>

          <div className="login__row">
            <span className="login__error" role="alert">{error}</span>
            {connection !== 'connected' && connection !== 'reconnecting' && <span className="login__status" role="status">
              {connection === 'unavailable' ? 'Mở UNO Desktop để kết nối.' :
                connection === 'connecting' ? 'Đang kết nối…' : 'Máy chủ chưa kết nối.'}
            </span>}
          </div>

          <button type="submit" className="btn btn--primary btn--block" disabled={busy || connection !== 'connected'}>
            {registering ? 'Tạo tài khoản' : 'Vào sảnh chơi'} <IconArrowRight />
          </button>
        </form>
      </main>
    </div>
  );
}
