const ORDER = { red: 0, yellow: 1, green: 2, blue: 3, wild: 4 };
const VALUE_ORDER = ['0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'skip', 'reverse', 'draw2', 'discard_all', 'wild', 'wild4'];

/** Sắp xếp bài trên tay theo màu rồi theo giá trị. */
export function sortHand(cards) {
  return [...cards].sort(
    (a, b) => ORDER[a.color] - ORDER[b.color] || VALUE_ORDER.indexOf(a.value) - VALUE_ORDER.indexOf(b.value),
  );
}
