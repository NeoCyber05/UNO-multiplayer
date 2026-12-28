import React from 'react';
import { renderToStaticMarkup } from 'react-dom/server';
import { StaticRouter } from 'react-router-dom/server';
import { describe, expect, it, vi } from 'vitest';
import { useSession } from '../net/session';
import CustomRoom from './CustomRoom.jsx';

vi.mock('../net/session', () => ({ useSession: vi.fn() }));

function renderRoom(room) {
  useSession.mockReturnValue({
    me: { userId: '1', name: 'Bách' },
    friends: [], invites: [], swaps: [], room, connection: 'connected',
  });
  return renderToStaticMarkup(
    <StaticRouter location="/custom"><CustomRoom /></StaticRouter>,
  );
}

describe('Custom room setup', () => {
  it('offers all four playable modes, including UNO Draft', () => {
    const html = renderRoom({
      code: 'AB12C3', mode: 'classic', hostSeat: 0,
      seats: [{ seat: 0, userId: '1', name: 'Bách' }, null, null, null],
    });
    for (const mode of ['Classic', '2 vs 2', 'Side to Side', 'UNO Draft']) {
      expect(html).toContain(mode);
    }
  });

  it('displays only the code the server assigned', () => {
    const html = renderRoom({
      code: 'AB12C3', mode: 'classic', hostSeat: 2,
      seats: [null, null, { seat: 2, userId: '1', name: 'Bách' }, null],
    });
    expect(html).toContain('<b class="display">AB12C3</b>');
    expect(html).toContain('Chủ phòng');
  });

  it('offers a seat change for every other seat and no redundant buttons', () => {
    const html = renderRoom({
      code: 'AB12C3', mode: 'classic', hostSeat: 0,
      seats: [{ seat: 0, userId: '1', name: 'Bách' }, { seat: 1, userId: '2', name: 'Lan' }, null,
        { seat: 3, isBot: true, name: 'Bot 4', botLevel: 'easy' }],
    });
    expect(html.match(/Đổi chỗ/g)).toHaveLength(2);
    expect(html.match(/Ngồi đây/g)).toHaveLength(1);
    expect(html).not.toContain('Mời bạn<');
    expect(html).not.toContain('Thêm bot vào mọi ô trống');
  });

  it('does not display a room that no longer contains the signed-in user', () => {
    const html = renderRoom({
      code: 'AB12C3', mode: 'classic', hostSeat: 0,
      seats: [{ seat: 0, userId: '2', name: 'Host' }, null, null, null],
    });
    expect(html).toBe('');
  });
});
