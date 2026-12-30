import React from 'react';
import { renderToStaticMarkup } from 'react-dom/server';
import { expect, it } from 'vitest';
import { FriendActions } from './FriendsModal.jsx';

const render = (friend) => renderToStaticMarkup(<FriendActions friend={{ name: 'Bách', ...friend }} />);

it('lets an accepted friend be removed whether online or offline', () => {
  const online = render({ online: true });
  expect(online).toContain('Xóa bạn Bách');
  expect(online).toContain('Mời');
  const offline = render({ online: false });
  expect(offline).toContain('Xóa bạn Bách');
  expect(offline).not.toContain('Mời');
});

it('offers to withdraw a sent request and only to answer a received one', () => {
  expect(render({ pending: true })).toContain('Thu hồi');
  const incoming = render({ pending: true, incoming: true, requestId: '2' });
  expect(incoming).toContain('Chấp nhận');
  expect(incoming).toContain('Từ chối');
  expect(incoming).not.toContain('Thu hồi');
});
