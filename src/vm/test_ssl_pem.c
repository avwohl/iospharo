/* Exercise the plugin interface used by Zodiac, without a socket or image.
 * scripts/test_ssl_pem.py supplies a temporary certificate and key. */
#include "plugins/sq.h"
#include "plugins/SqueakSSL.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d failed: %s\n", __LINE__, #expr); return 1; \
} } while (0)

int main(int argc, char **argv)
{
    CHECK(argc == 2 || argc == 3);
    sqInt client = sqCreateSSL(), server = sqCreateSSL();
    CHECK(client && server && client != server);
    char request[32768], response[32768], clear[128];
    char message[] = "secure";
    sqInt received = 0;
    int sent = 0;
    for (int step = 0; step < 12 && !sent; step++) {
        sqInt n = sqConnectSSL(client, response, received, request, sizeof request);
        if (step == 0) {
            CHECK(n > 0);
            if (argc == 3) {
                /* Failed setup must leave the same handle ready for a retry. */
                CHECK(sqSetStringPropertySSL(server, SQSSL_PROP_CERTNAME, argv[2], strlen(argv[2])));
                CHECK(sqAcceptSSL(server, request, n, response, sizeof response) == SQSSL_GENERIC_ERROR);
                CHECK(sqGetIntPropertySSL(server, SQSSL_PROP_SSLSTATE) == SQSSL_UNUSED);
            }
            CHECK(sqSetStringPropertySSL(server, SQSSL_PROP_CERTNAME, argv[1], strlen(argv[1])));
        }
        if (n == SQSSL_OK) {
            /* In TLS 1.3 the client may send Finished with its first request. */
            n = sqEncryptSSL(client, message, sizeof message, request, sizeof request);
            sent = 1;
        }
        CHECK(n > 0);
        if (sqGetIntPropertySSL(server, SQSSL_PROP_SSLSTATE) != SQSSL_CONNECTED) {
            received = sqAcceptSSL(server, request, n, response, sizeof response);
            CHECK(received >= 0);
            n = 0;
        }
        if (sent) {
            CHECK(sqGetIntPropertySSL(server, SQSSL_PROP_SSLSTATE) == SQSSL_CONNECTED);
            CHECK(sqDecryptSSL(server, request, n, clear, sizeof clear) == sizeof message);
            CHECK(memcmp(message, clear, sizeof message) == 0);
        }
    }
    CHECK(sent);
    CHECK(sqDestroySSL(client) && sqDestroySSL(server));
    return 0;
}
