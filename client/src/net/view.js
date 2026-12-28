// Người bỏ trận giao ghế cho bot nhưng ghế vẫn mang userId; bot có từ đầu thì userId là '0'.
const hasLeft = (player) => player.isBot && player.userId !== '0';

export function toTableView(snapshot, receivedAt) {
  const relative = (seat) => (seat - snapshot.viewerSeat + 4) % 4;
  const players = [];
  for (const player of snapshot.players) {
    const index = relative(player.seat);
    players[index] = {
      ...player,
      id: player.isBot ? `bot-${player.seat}` : player.userId,
      isHuman: index === 0,
      left: hasLeft(player),
      unoCalls: index === 0 ? snapshot.unoCalls : undefined,
      handVisible: Array.isArray(player.hand),
      hand: player.hand ?? Array.from({ length: player.cardCount }, (_, slot) => ({
        id: `hidden-${player.seat}-${slot}`,
      })),
    };
  }
  return {
    players,
    turn: relative(snapshot.turn),
    draft: snapshot.phase === 'DRAFT' ? { turn: snapshot.draftTurn, offers: snapshot.offers } : null,
    winner: snapshot.winner,
    discard: [snapshot.topCard],
    drawCount: snapshot.drawCount,
    currentColor: snapshot.currentColor,
    direction: snapshot.direction,
    hasDrawn: snapshot.canPass,
    drawnCardId: snapshot.canPass ? snapshot.legalCardIds[0] : null,
    durationMs: snapshot.durationMs,
    localDeadline: receivedAt + snapshot.deadline - snapshot.serverNowMs,
    receivedAt,
    viewerSeat: snapshot.viewerSeat,
  };
}

export function turnPayload(snapshot, payload = {}) {
  return { matchId: snapshot.matchId, turnNo: snapshot.turnNo, ...payload };
}

export const signed = (delta) => (delta >= 0 ? `+${delta}` : `${delta}`);

export function toMatchSummary(result, viewerSeat) {
  const teams = result.mode === '2v2' || result.mode === 'side';
  const players = result.players.map((player) => ({
    ...player,
    id: player.isBot ? `bot-${player.seat}` : player.userId,
    isHuman: player.seat === viewerSeat,
    left: hasLeft(player),
    eloDelta: result.ranked ? player.eloAfter - player.eloBefore : null,
    isWinner: !hasLeft(player) && (teams ? player.team === result.winnerTeam : player.seat === result.winnerSeat),
  }));
  const me = players.find((player) => player.isHuman);
  return {
    ...result,
    players,
    teams,
    myTeam: me.team,
    won: me.isWinner,
    // Thắng vì đối thủ bỏ trận hết chứ không phải vì hết bài.
    walkover: me.isWinner && players.every((player) => player.left || player === me || (teams && player.team === me.team)),
    winnerId: players.find((player) => player.seat === result.winnerSeat)?.id,
    durationSec: Math.floor(result.durationMs / 1000),
    eloBefore: me.eloBefore,
    eloDelta: me.eloDelta,
  };
}
