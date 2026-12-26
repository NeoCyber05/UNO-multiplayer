import React from 'react';
import { flushSync } from 'react-dom';
import ReactDOM from 'react-dom/client';
import { HashRouter } from 'react-router-dom';
import App from './App.jsx';
import { SessionProvider } from './net/session.jsx';
import './styles/fonts.css';
import './styles/theme.css';
import './styles/polish.css';

// Desktop báo trạng thái kết nối khi trang tải xong. Render đồng bộ để SessionProvider kịp lắng nghe.
flushSync(() => ReactDOM.createRoot(document.getElementById('root')).render(
  <React.StrictMode>
    <HashRouter>
      <SessionProvider>
        <App />
      </SessionProvider>
    </HashRouter>
  </React.StrictMode>,
));
