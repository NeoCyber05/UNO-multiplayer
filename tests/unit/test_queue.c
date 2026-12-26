#include "server/lobby/queue.h"

#include <assert.h>
#include <string.h>

enum { SEATS = 4 };

static QueueEntry solo(UserId user) {
    QueueEntry entry = {.users = {user, 0}, .count = 1, .elo = 1500};
    return entry;
}

static QueueEntry party(UserId first, UserId second) {
    QueueEntry entry = {.users = {first, second}, .count = 2, .elo = 1500};
    return entry;
}

static void addSolo(Queue *queue, Mode mode, UserId user) {
    QueueEntry entry = solo(user);
    assert(queueAdd(queue, mode, &entry) == OK);
}

static void addParty(Queue *queue, Mode mode, UserId first, UserId second) {
    QueueEntry entry = party(first, second);
    assert(queueAdd(queue, mode, &entry) == OK);
}

static void addRated(Queue *queue, Mode mode, UserId user, int elo) {
    QueueEntry entry = solo(user);
    entry.elo = elo;
    assert(queueAdd(queue, mode, &entry) == OK);
}

static void testClassicFifo(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    UserId seats[SEATS];
    size_t indexes[SEATS];
    size_t entryCount = 0;

    addSolo(queue, CLASSIC, 11);
    addSolo(queue, CLASSIC, 12);
    addSolo(queue, CLASSIC, 13);
    assert(!queuePick(queue, CLASSIC, seats, indexes, &entryCount));

    addSolo(queue, CLASSIC, 14);
    assert(queuePick(queue, CLASSIC, seats, indexes, &entryCount));
    assert(entryCount == 4);
    assert(seats[0] == 11 && seats[1] == 12 && seats[2] == 13 && seats[3] == 14);

    queueTake(queue, CLASSIC, indexes, entryCount);
    assert(!queueContains(queue, 11) && !queueContains(queue, 14));
    assert(!queuePick(queue, CLASSIC, seats, indexes, &entryCount));
    queueDestroy(queue);
}

static void testModesDoNotMix(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    UserId seats[SEATS];
    size_t indexes[SEATS];
    size_t entryCount = 0;

    addSolo(queue, CLASSIC, 1);
    addSolo(queue, CLASSIC, 2);
    addSolo(queue, DRAFT, 3);
    addSolo(queue, DRAFT, 4);
    assert(!queuePick(queue, CLASSIC, seats, indexes, &entryCount));
    assert(!queuePick(queue, DRAFT, seats, indexes, &entryCount));
    queueDestroy(queue);
}

static void testTwoVTwoTwoParties(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    UserId seats[SEATS];
    size_t indexes[SEATS];
    size_t entryCount = 0;

    addParty(queue, TWO_V_TWO, 21, 22);
    addParty(queue, TWO_V_TWO, 23, 24);
    assert(queuePick(queue, TWO_V_TWO, seats, indexes, &entryCount));
    assert(entryCount == 2);
    /* 2v2 teams are seats {0,2} and {1,3}; each party must share a team. */
    assert(seats[0] == 21 && seats[2] == 22);
    assert(seats[1] == 23 && seats[3] == 24);
    queueDestroy(queue);
}

static void testSideTwoParties(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    UserId seats[SEATS];
    size_t indexes[SEATS];
    size_t entryCount = 0;

    addParty(queue, SIDE, 41, 42);
    addParty(queue, SIDE, 43, 44);
    assert(queuePick(queue, SIDE, seats, indexes, &entryCount));
    assert(entryCount == 2);
    /* Side teams are seats {0,1} and {2,3}. */
    assert(seats[0] == 41 && seats[1] == 42);
    assert(seats[2] == 43 && seats[3] == 44);
    queueDestroy(queue);
}

/* Checks the picked indexes, oldest first then by ELO gap, and the seat order. */
static void assertPick(const Queue *queue, Mode mode, const size_t expectedIdx[],
                       size_t expectedCount, const UserId expectedSeats[SEATS]) {
    UserId seats[SEATS];
    size_t indexes[SEATS];
    size_t entryCount = 0;
    assert(queuePick(queue, mode, seats, indexes, &entryCount));
    assert(entryCount == expectedCount);
    for (size_t index = 0; index < expectedCount; index++) {
        assert(indexes[index] == expectedIdx[index]);
    }
    for (size_t seat = 0; seat < SEATS; seat++) {
        assert(seats[seat] == expectedSeats[seat]);
    }
}

static void testPartySoloPartyMatchesBothParties(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    addParty(queue, TWO_V_TWO, 81, 82);
    addSolo(queue, TWO_V_TWO, 83);
    addParty(queue, TWO_V_TWO, 84, 85);
    const size_t expectedIdx[] = {0, 2};
    const UserId expectedSeats[SEATS] = {81, 84, 82, 85};
    assertPick(queue, TWO_V_TWO, expectedIdx, 2, expectedSeats);
    queueDestroy(queue);
}

static void testLoneSoloDoesNotStallParties(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    addSolo(queue, SIDE, 91);
    addParty(queue, SIDE, 92, 93);
    addParty(queue, SIDE, 94, 95);
    addParty(queue, SIDE, 96, 97);
    const size_t expectedIdx[] = {1, 2};
    const UserId expectedSeats[SEATS] = {92, 93, 94, 95};
    assertPick(queue, SIDE, expectedIdx, 2, expectedSeats);
    queueDestroy(queue);
}

/* A party and two solos make four players, but they never share a match. */
static void testSolosAndPartiesNeverMeet(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    UserId seats[SEATS];
    size_t indexes[SEATS];
    size_t entryCount = 0;
    bool changed[QUEUE_MAX_ENTRIES];
    addSolo(queue, TWO_V_TWO, 101);
    addParty(queue, TWO_V_TWO, 102, 103);
    addSolo(queue, TWO_V_TWO, 104);
    assert(!queuePick(queue, TWO_V_TWO, seats, indexes, &entryCount));
    assert(queueWiden(queue, TWO_V_TWO, QUEUE_ANYONE_MS, changed));
    assert(!queuePick(queue, TWO_V_TWO, seats, indexes, &entryCount));

    addSolo(queue, TWO_V_TWO, 105);
    addSolo(queue, TWO_V_TWO, 106);
    const size_t soloIdx[] = {0, 2, 3, 4};
    const UserId soloSeats[SEATS] = {101, 104, 105, 106};
    assertPick(queue, TWO_V_TWO, soloIdx, 4, soloSeats);
    queueTake(queue, TWO_V_TWO, soloIdx, 4);
    assert(queueContains(queue, 102) && queueContains(queue, 103));
    queueDestroy(queue);
}

static void testPartyPicksClosestParty(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    const int elos[] = {1500, 1580, 1520};
    for (int index = 0; index < 3; index++) {
        QueueEntry entry = party((UserId)(index * 2 + 1), (UserId)(index * 2 + 2));
        entry.elo = elos[index];
        assert(queueAdd(queue, SIDE, &entry) == OK);
    }
    const size_t expectedIdx[] = {0, 2};
    const UserId expectedSeats[SEATS] = {1, 2, 5, 6};
    assertPick(queue, SIDE, expectedIdx, 2, expectedSeats);
    queueDestroy(queue);
}

static void testValidation(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);

    QueueEntry classicParty = party(61, 62);
    assert(queueAdd(queue, CLASSIC, &classicParty) == INVALID_ACTION);
    assert(queueAdd(queue, DRAFT, &classicParty) == INVALID_ACTION);
    assert(!queueContains(queue, 61));

    addSolo(queue, CLASSIC, 63);
    QueueEntry duplicate = solo(63);
    assert(queueAdd(queue, CLASSIC, &duplicate) == BUSY);
    assert(queueAdd(queue, DRAFT, &duplicate) == BUSY);
    QueueEntry overlapping = party(64, 63);
    assert(queueAdd(queue, TWO_V_TWO, &overlapping) == BUSY);
    assert(!queueContains(queue, 64));

    QueueEntry bot = solo(0);
    assert(queueAdd(queue, CLASSIC, &bot) == BAD_REQUEST);
    QueueEntry self = party(65, 65);
    assert(queueAdd(queue, SIDE, &self) == BAD_REQUEST);
    queueDestroy(queue);
}

static void testRemoveDropsWholeParty(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);

    addSolo(queue, TWO_V_TWO, 70);
    addParty(queue, TWO_V_TWO, 71, 72);
    Mode mode = CLASSIC;
    QueueEntry removed;
    memset(&removed, 0, sizeof removed);
    assert(queueRemove(queue, 72, &mode, &removed));
    assert(mode == TWO_V_TWO);
    assert(removed.count == 2 && removed.users[0] == 71 && removed.users[1] == 72);
    assert(!queueContains(queue, 71) && !queueContains(queue, 72));
    assert(queueContains(queue, 70));
    assert(!queueRemove(queue, 72, &mode, &removed));
    queueDestroy(queue);
}

static void testRangeWidens(void) {
    assert(queueRange(0) == QUEUE_RANGE_START);
    assert(queueRange(QUEUE_RANGE_STEP_MS - 1) == QUEUE_RANGE_START);
    assert(queueRange(QUEUE_RANGE_STEP_MS) == QUEUE_RANGE_START + QUEUE_RANGE_STEP);
    assert(queueRange(QUEUE_ANYONE_MS - 1) < QUEUE_RANGE_ANY);
    assert(queueRange(QUEUE_ANYONE_MS) == QUEUE_RANGE_ANY);
}

/* The far player is left waiting until its own range, or the oldest one's, covers the gap. */
static void testFarEloWaitsThenMatches(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    UserId seats[SEATS];
    size_t indexes[SEATS];
    size_t entryCount = 0;
    bool changed[QUEUE_MAX_ENTRIES];

    addRated(queue, CLASSIC, 1, 1500);
    addRated(queue, CLASSIC, 2, 1520);
    addRated(queue, CLASSIC, 3, 1480);
    addRated(queue, CLASSIC, 4, 2200);
    assert(!queuePick(queue, CLASSIC, seats, indexes, &entryCount));
    assert(!queueWiden(queue, CLASSIC, QUEUE_RANGE_STEP_MS - 1, changed));
    assert(queueWiden(queue, CLASSIC, QUEUE_RANGE_STEP_MS, changed));
    assert(changed[0] && changed[3]);
    assert(!queuePick(queue, CLASSIC, seats, indexes, &entryCount));
    assert(queueWiden(queue, CLASSIC, QUEUE_ANYONE_MS, changed));
    assert(queuePick(queue, CLASSIC, seats, indexes, &entryCount));
    assert(entryCount == 4);
    queueDestroy(queue);
}

static void testPicksClosestEloAroundOldest(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    addRated(queue, CLASSIC, 1, 1500);
    addRated(queue, CLASSIC, 2, 1590);
    addRated(queue, CLASSIC, 3, 1410);
    addRated(queue, CLASSIC, 4, 1505);
    addRated(queue, CLASSIC, 5, 1510);
    addRated(queue, CLASSIC, 6, 1495);
    const size_t expectedIdx[] = {0, 3, 5, 4};
    const UserId expectedSeats[SEATS] = {1, 4, 6, 5};
    assertPick(queue, CLASSIC, expectedIdx, 4, expectedSeats);
    queueDestroy(queue);
}

/* An unmatched player at the head must not block four close players behind it. */
static void testFarHeadDoesNotBlockQueue(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    addRated(queue, CLASSIC, 1, 2200);
    for (UserId user = 2; user <= 5; user++) addRated(queue, CLASSIC, user, 1500);
    const size_t expectedIdx[] = {1, 2, 3, 4};
    const UserId expectedSeats[SEATS] = {2, 3, 4, 5};
    assertPick(queue, CLASSIC, expectedIdx, 4, expectedSeats);
    queueDestroy(queue);
}

static void testSoloTeamsAreBalanced(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    addRated(queue, TWO_V_TWO, 1, 1590);
    addRated(queue, TWO_V_TWO, 2, 1510);
    addRated(queue, TWO_V_TWO, 3, 1580);
    addRated(queue, TWO_V_TWO, 4, 1500);
    /* 1590 + 1500 against 1510 + 1580; 2v2 teams are seats {0,2} and {1,3}. */
    const size_t expectedIdx[] = {0, 2, 1, 3};
    const UserId expectedSeats[SEATS] = {1, 3, 4, 2};
    assertPick(queue, TWO_V_TWO, expectedIdx, 4, expectedSeats);
    queueDestroy(queue);
}

static void testFullQueueStillPicks(void) {
    Queue *queue = NULL;
    assert(queueInit(&queue) == OK);
    UserId seats[SEATS];
    size_t indexes[SEATS];
    size_t entryCount = 0;
    for (int index = 0; index < QUEUE_MAX_ENTRIES; index++) {
        addRated(queue, CLASSIC, (UserId)index + 1, 1000 + index);
    }
    assert(queuePick(queue, CLASSIC, seats, indexes, &entryCount));
    assert(entryCount == 4 && indexes[0] == 0 && indexes[3] == 3);
    queueDestroy(queue);
}

int main(void) {
    testRangeWidens();
    testFarEloWaitsThenMatches();
    testPicksClosestEloAroundOldest();
    testFarHeadDoesNotBlockQueue();
    testSoloTeamsAreBalanced();
    testFullQueueStillPicks();
    testClassicFifo();
    testModesDoNotMix();
    testTwoVTwoTwoParties();
    testSideTwoParties();
    testPartySoloPartyMatchesBothParties();
    testLoneSoloDoesNotStallParties();
    testSolosAndPartiesNeverMeet();
    testPartyPicksClosestParty();
    testValidation();
    testRemoveDropsWholeParty();
    return 0;
}
