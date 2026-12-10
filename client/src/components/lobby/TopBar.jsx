import Avatar from '../Avatar.jsx';
import RankBadge from '../RankBadge.jsx';
import { IconGear } from '../Icons.jsx';
import { ASSETS } from '../../config/assets';

export default function TopBar({ me, onProfile, onSettings }) {
  return (
    <header className="topbar">
      <button type="button" className="topbar__profile" onClick={onProfile} aria-label="Hồ sơ">
        <Avatar person={me} size={58} shape="square" />
        <span className="topbar__info">
          <span className="topbar__row">
            <span className="topbar__name">{me.name}</span>
            <span className="topbar__elo">
              <RankBadge elo={me.elo} size={32} /> {me.elo.toLocaleString('vi-VN')}
            </span>
          </span>
        </span>
      </button>

      <div className="topbar__logo">
        {ASSETS.logo ? <img src={ASSETS.logo} alt="UNO" /> : <span className="display">UNO</span>}
        <small>ONLINE</small>
      </div>

      <div className="topbar__actions">
        <button type="button" className="topbar__btn" onClick={onSettings} aria-label="Cài đặt">
          <IconGear size={22} />
        </button>
      </div>
    </header>
  );
}
