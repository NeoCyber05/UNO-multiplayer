import { expect, it } from 'vitest';
import { validDisplayName } from './displayName';

it('accepts printable ASCII names up to 16 characters', () => {
  expect(validDisplayName('Nguyen Van Thanh')).toBe(true);
  expect(validDisplayName('A-N_1!')).toBe(true);
  expect(validDisplayName('a'.repeat(16))).toBe(true);
  expect(validDisplayName('a'.repeat(17))).toBe(false);
});

it('rejects accented letters, emoji, blank names, and control characters', () => {
  expect(validDisplayName('Nguyễn Văn Thành')).toBe(false);
  expect(validDisplayName('Alice 🃏')).toBe(false);
  expect(validDisplayName('  ')).toBe(false);
  expect(validDisplayName('A\nB')).toBe(false);
});
