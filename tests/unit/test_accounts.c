#include "server/auth/accounts.h"
#include "server/app.h"
#include "server/storage/store.h"
#include "shared/contracts.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void testEmailValidation(void) {
    /* Valid emails: lowercase ASCII, contains @, local and domain >= 1, length 3..254 */
    assert(accountsValidateEmail("test@example.com") == true);
    assert(accountsValidateEmail("user.name+tag@sub.domain.org") == true);
    assert(accountsValidateEmail("a@b.c") == true);
    assert(accountsValidateEmail("u_123-x@uno.vn") == true);

    /* Invalid emails */
    assert(accountsValidateEmail(NULL) == false);
    assert(accountsValidateEmail("") == false);
    assert(accountsValidateEmail("a@") == false);
    assert(accountsValidateEmail("@b.com") == false);
    assert(accountsValidateEmail("testexample.com") == false); /* missing @ */
    assert(accountsValidateEmail("a@@b.com") == false); /* double @ */

    /* Length boundaries */
    assert(accountsValidateEmail("a@b") == true); /* length 3 */
    assert(accountsValidateEmail("ab") == false); /* length 2 */

    char longEmail[300];
    memset(longEmail, 'a', 250);
    strcpy(longEmail + 250, "@b.com"); /* 256 bytes > 254 */
    assert(accountsValidateEmail(longEmail) == false);

    memset(longEmail, 'a', 248);
    strcpy(longEmail + 248, "@b.c"); /* exactly 252 bytes <= 254 */
    assert(accountsValidateEmail(longEmail) == true);
}

static void testPasswordValidation(void) {
    /* Valid: length 6..128 */
    assert(accountsValidatePassword("123456") == true);
    assert(accountsValidatePassword("P@ssw0rd!#%^&*()") == true);

    char pass128[129];
    memset(pass128, 'x', 128);
    pass128[128] = '\0';
    assert(accountsValidatePassword(pass128) == true);

    /* Invalid */
    assert(accountsValidatePassword(NULL) == false);
    assert(accountsValidatePassword("") == false);
    assert(accountsValidatePassword("12345") == false); /* length 5 < 6 */

    char pass129[130];
    memset(pass129, 'x', 129);
    pass129[129] = '\0';
    assert(accountsValidatePassword(pass129) == false); /* length 129 > 128 */
}

static void testNameValidation(void) {
    assert(accountsValidateName("Alice") == true);
    assert(accountsValidateName("A") == true);
    assert(accountsValidateName("A-N_1!") == true);
    assert(accountsValidateName("Nguyen Van Thanh") == true);
    assert(accountsValidateName("12345678901234567") == false);
    assert(accountsValidateName(NULL) == false);
    assert(accountsValidateName("") == false);
    assert(accountsValidateName("  ") == false);
}

static void testAvatarValidation(void) {
    assert(accountsValidateAvatar("fox") == true);
    assert(accountsValidateAvatar("panda") == true);
    assert(accountsValidateAvatar("custom_avatar") == true);

    /* Invalid avatars: NULL, empty, or >= AVATAR_SIZE */
    assert(accountsValidateAvatar(NULL) == false);
    assert(accountsValidateAvatar("") == false);
    assert(accountsValidateAvatar("avatar_name_exceeding_31_bytes_limit") == false);
}

static void testTokenGeneration(void) {
    char tokens[20][65];
    for (int i = 0; i < 20; i++) {
        accountsGenerateToken(tokens[i]);
        assert(strlen(tokens[i]) == 64);
        /* Check lowercase hex chars */
        for (int j = 0; j < 64; j++) {
            char character = tokens[i][j];
            bool isDigit = character >= '0' && character <= '9';
            assert(isDigit || (character >= 'a' && character <= 'f'));
        }
        /* Check uniqueness among generated tokens */
        for (int k = 0; k < i; k++) {
            assert(strcmp(tokens[i], tokens[k]) != 0);
        }
    }
}

static void testTagGeneration(void) {
    char tag[32];
    accountsFormatTag(1, tag);
    assert(strcmp(tag, "UNO#1") == 0);

    accountsFormatTag(42, tag);
    assert(strcmp(tag, "UNO#42") == 0);

    accountsFormatTag(100500, tag);
    assert(strcmp(tag, "UNO#100500") == 0);
}

/* Tokens must come from the OS, so replaying the rand() seed must not reproduce one. */
static void testTokenIgnoresRandSeed(void) {
    char first[SESSION_TOKEN_SIZE];
    char second[SESSION_TOKEN_SIZE];
    srand(1);
    accountsGenerateToken(first);
    srand(1);
    accountsGenerateToken(second);
    assert(strlen(first) == SESSION_TOKEN_SIZE - 1);
    assert(strcmp(first, second) != 0);
}

/* Sends RESUME through the public handler; the caller checks the result with sessionsFindUser. */
static void sendResume(App *app, ConnId conn, const char *token) {
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "token", json_object_new_string(token));
    Envelope envelope = {1, "RESUME", payload};
    assert(accountsHandle(app, conn, &envelope) == OK);
    json_object_put(payload);
}

static void testSessionLifecycle(void) {
    App *app = calloc(1, sizeof(App));
    assert(app != NULL);
    assert(appInit(app, "127.0.0.1", 0, ":memory:") == OK);

    /* Allocate slot 0 with generation 1 */
    app->slots[0].active = true;
    app->slots[0].generation = 1;

    ConnId conn1 = {0, 1};
    UserId outUserId = 0;

    /* Before authentication, sessionsFindUser returns UNAUTHENTICATED */
    assert(sessionsFindUser(app, conn1, &outUserId) == UNAUTHENTICATED);

    /* Bind session to conn1 */
    char token1[65];
    accountsGenerateToken(token1);
    assert(sessionsCreate(app, conn1, 42, token1) == OK);

    /* Now sessionsFindUser returns UserId 42 */
    assert(sessionsFindUser(app, conn1, &outUserId) == OK);
    assert(outUserId == 42);

    /* Stale generation conn returns UNAUTHENTICATED */
    ConnId staleConn = {0, 99};
    assert(sessionsFindUser(app, staleConn, &outUserId) == UNAUTHENTICATED);

    /* Resume from a new connection (slot 1, generation 1) using token1 */
    app->slots[1].active = true;
    app->slots[1].generation = 1;
    ConnId conn2 = {1, 1};

    /* Resume with wrong token fails */
    const char *invalidToken = "invalid_token_0000000000000000000000000000000000000000000000000000000";
    sendResume(app, conn2, invalidToken);
    assert(sessionsFindUser(app, conn2, &outUserId) == UNAUTHENTICATED);

    /* Resume with valid token1 succeeds */
    sendResume(app, conn2, token1);
    outUserId = 0;
    assert(sessionsFindUser(app, conn2, &outUserId) == OK);
    assert(outUserId == 42);

    /* The previous connection conn1 should be unbound after new login/resume */
    assert(sessionsFindUser(app, conn1, &outUserId) == UNAUTHENTICATED);

    /* Disconnect conn2 */
    sessionsDisconnect(app, conn2);
    assert(sessionsFindUser(app, conn2, &outUserId) == UNAUTHENTICATED);

    /* But token1 can still be resumed after disconnect! */
    app->slots[2].active = true;
    app->slots[2].generation = 1;
    ConnId conn3 = {2, 1};
    sendResume(app, conn3, token1);
    assert(sessionsFindUser(app, conn3, &outUserId) == OK);
    assert(outUserId == 42);

    /* Logout explicitly revokes token */
    sessionsLogout(app, conn3);
    assert(sessionsFindUser(app, conn3, &outUserId) == UNAUTHENTICATED);

    /* Resuming with revoked token now fails */
    sendResume(app, conn3, token1);
    assert(sessionsFindUser(app, conn3, &outUserId) == UNAUTHENTICATED);

    appCleanup(app);
    free(app);
}

int main(void) {
    testEmailValidation();
    testPasswordValidation();
    testNameValidation();
    testAvatarValidation();
    testTokenGeneration();
    testTagGeneration();
    testTokenIgnoresRandSeed();
    testSessionLifecycle();

    puts("accounts: OK");
    return 0;
}
