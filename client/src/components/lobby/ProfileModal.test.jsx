import React from 'react';
import { renderToStaticMarkup } from 'react-dom/server';
import { expect, it } from 'vitest';
import { History } from './ProfileModal.jsx';

const render = (match) => renderToStaticMarkup(
  <History matches={[{ matchId: 'm1', mode: '2v2', won: true, delta: 0, when: 1798482676000, ...match }]} />,
);

it('shows the ELO change of a ranked match', () => {
  const html = render({ ranked: true, delta: 24 });
  expect(html).toContain('Xếp hạng');
  expect(html).toContain('+24 ELO');
  expect(render({ ranked: true, won: false, delta: -22 })).toContain('-22 ELO');
});

it('marks a custom room match as unranked and formats its time', () => {
  const html = render({ ranked: false });
  expect(html).toContain('Phòng Custom');
  expect(html).toContain('Không tính ELO');
  expect(html).not.toContain('1798482676000');
  expect(html).not.toContain('undefined');
});
