import { describe, expect, it } from 'vitest';
import snapshots from '../../../tests/fixtures/views.json';
import { toMatchSummary, toTableView, turnPayload } from './view';

describe('wire table view', () => {
  it.each(snapshots)('rotates $mode without renumbering seats or teams', (snapshot) => {
    const table = toTableView(snapshot, 42);
    expect(table.players[0].seat).toBe(snapshot.viewerSeat);
    expect(table.players[table.turn].seat).toBe(snapshot.turn);
    for (const player of table.players) {
      expect(player.team).toBe(snapshot.players[player.seat].team);
      expect(player.hand).toHaveLength(player.cardCount);
      if (!snapshot.players[player.seat].hand) {
        expect(player.hand.every((card) => !card.color && !card.value)).toBe(true);
      }
    }
    expect(table.discard).toEqual([snapshot.topCard]);
    expect(turnPayload(snapshot, { cardId: 'c17' })).toEqual({
      matchId: snapshot.matchId, turnNo: snapshot.turnNo, cardId: 'c17',
    });
  });

  it('marks a seat whose player left, but not a bot from the lobby', () => {
    const [base] = snapshots;
    const players = base.players.map((player) => player.name === 'An' ? { ...player, isBot: true } : player);
    const table = toTableView({ ...base, players }, 0);
    expect(table.players.filter((player) => player.left).map((player) => player.name)).toEqual(['An']);

    const summary = toMatchSummary({
      mode: '2v2', winnerSeat: 0, winnerTeam: 0, durationMs: 1000, ranked: true,
      players: [0, 1, 2, 3].map((seat) => ({
        seat, userId: String(seat + 10), team: seat % 2, isBot: seat === 0, eloBefore: 1000, eloAfter: 1000,
      })),
    }, 2);
    expect(summary.won).toBe(true);
    expect(summary.players[0]).toMatchObject({ left: true, isWinner: false });
  });

  it('uses the finished result for the viewer and their ELO', () => {
    const result = {
      mode: '2v2', winnerSeat: 0, winnerTeam: 0, durationMs: 57500, ranked: true,
      players: [0, 1, 2, 3].map((seat) => ({
        seat, userId: String(seat + 10), team: seat % 2,
        cardsLeft: seat ? 3 : 0, eloBefore: 1500, eloAfter: seat % 2 ? 1483 : 1517,
      })),
    };
    const summary = toMatchSummary(result, 2);
    expect(summary).toMatchObject({ won: true, walkover: false, eloDelta: 17, winnerId: '10', durationSec: 57 });
    expect(summary.players.map((player) => player.eloDelta)).toEqual([17, -17, 17, -17]);
    expect(toMatchSummary({ ...result, ranked: false }, 2).players[0].eloDelta).toBeNull();
    expect(summary.players.filter((player) => player.isHuman).map((player) => player.seat)).toEqual([2]);
  });

  it('reports a walkover only when every opponent left', () => {
    const summaryWith = (mode, bots) => toMatchSummary({
      mode, winnerSeat: 0, winnerTeam: mode === '2v2' ? 0 : -1, durationMs: 0, ranked: true,
      players: [0, 1, 2, 3].map((seat) => ({
        seat, userId: String(seat + 10), team: mode === '2v2' ? seat % 2 : -1, isBot: bots.includes(seat),
        cardsLeft: 5, eloBefore: 1000, eloAfter: 1000,
      })),
    }, 0);
    expect(summaryWith('classic', [1, 2, 3])).toMatchObject({ won: true, walkover: true });
    expect(summaryWith('classic', [1, 2]).walkover).toBe(false);
    expect(summaryWith('2v2', [1, 3]).walkover).toBe(true);
    expect(summaryWith('2v2', [1, 2]).walkover).toBe(false);
  });
});
