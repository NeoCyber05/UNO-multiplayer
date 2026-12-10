const MAX_NAME_LENGTH = 16;
export const INVALID_DISPLAY_NAME = 'Dùng 1–16 ký tự không dấu, ví dụ Nguyen Van A.';

export function validDisplayName(value) {
  const name = value.trim();
  // ASCII in được nằm từ dấu cách đến dấu ngã.
  return name.length > 0 && name.length <= MAX_NAME_LENGTH && !/[^ -~]/.test(name);
}
