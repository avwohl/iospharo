/* A Zodiac server identity stays in memory. Security.framework checks the
 * certificate/key pair directly, without importing it into a keychain. */
#include "sqMacSSLIdentity.h"
#include "sqSSLPEM.h"

typedef struct {
    const uint8_t *bytes;
    size_t len;
} Slice;

/* Take one definite-length DER element without reading past its container. */
static int take(Slice *input, uint8_t tag, Slice *value)
{
    if (input->len < 2 || input->bytes[0] != tag) return 0;
    size_t header = 2, len = input->bytes[1];
    if (len & 128) {
        size_t count = len & 127;
        if (!count || count > 3 || count > input->len - 2 || !input->bytes[2])
            return 0;
        len = 0;
        while (count--) len = (len << 8) | input->bytes[header++];
        if (len < 128) return 0;
    }
    if (len > input->len - header) return 0;
    *value = (Slice){input->bytes + header, len};
    input->bytes += header + len;
    input->len -= header + len;
    return 1;
}

static SecKeyRef importKey(Slice data, CFStringRef type)
{
    const void *keys[] = {kSecAttrKeyType, kSecAttrKeyClass};
    const void *values[] = {type, kSecAttrKeyClassPrivate};
    CFDictionaryRef attrs = CFDictionaryCreate(NULL, keys, values, 2,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDataRef bytes = CFDataCreateWithBytesNoCopy(NULL, data.bytes, data.len, kCFAllocatorNull);
    SecKeyRef key = attrs && bytes ? SecKeyCreateWithData(bytes, attrs, NULL) : NULL;
    if (bytes) CFRelease(bytes);
    if (attrs) CFRelease(attrs);
    return key;
}

static SecKeyRef privateKey(const char *label, Slice data)
{
    static const uint8_t rsa[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01};
    static const uint8_t ec[] = {0x2a,0x86,0x48,0xce,0x3d,0x02,0x01};
    Slice seq, version, algorithm, oid;
    if (!strcmp(label, "PRIVATE KEY")) {
        /* PKCS#8 wraps the algorithm-specific private key in an OCTET STRING. */
        if (!take(&data, 0x30, &seq) || data.len ||
            !take(&seq, 0x02, &version) || version.len != 1 || version.bytes[0] != 0 ||
            !take(&seq, 0x30, &algorithm) || !take(&algorithm, 0x06, &oid) ||
            !take(&seq, 0x04, &data)) return NULL;
        if (oid.len == sizeof(rsa) && !memcmp(oid.bytes, rsa, sizeof(rsa)))
            label = "RSA PRIVATE KEY";
        else if (oid.len == sizeof(ec) && !memcmp(oid.bytes, ec, sizeof(ec)))
            label = "EC PRIVATE KEY";
        else return NULL;
    }
    if (!strcmp(label, "RSA PRIVATE KEY"))
        return importKey(data, kSecAttrKeyTypeRSA); /* PKCS#1 */

    /* SEC1 stores the scalar and public point separately. Apple expects the
       uncompressed point followed by the fixed-width scalar (X9.63). */
    Slice scalar, parameters, publicKey, bits;
    if (strcmp(label, "EC PRIVATE KEY") ||
        !take(&data, 0x30, &seq) || data.len ||
        !take(&seq, 0x02, &version) || version.len != 1 || version.bytes[0] != 1 ||
        !take(&seq, 0x04, &scalar) || !scalar.len || scalar.len > 66) return NULL;
    take(&seq, 0xa0, &parameters); /* optional named curve */
    if (!take(&seq, 0xa1, &publicKey) || seq.len ||
        !take(&publicKey, 0x03, &bits) || publicKey.len ||
        bits.len != 2 + 2 * scalar.len || bits.bytes[0] || bits.bytes[1] != 4)
        return NULL;
    uint8_t raw[1 + 3 * 66];
    memcpy(raw, bits.bytes + 1, bits.len - 1);
    memcpy(raw + bits.len - 1, scalar.bytes, scalar.len);
    SecKeyRef key = importKey((Slice){raw, bits.len - 1 + scalar.len},
                              kSecAttrKeyTypeECSECPrimeRandom);
    memset_s(raw, sizeof(raw), 0, sizeof(raw));
    return key;
}

/* Decode one PEM body in place. Encrypted PEM headers are not base64. */
static size_t decode(char *body, const char *end)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned acc = 0, bits = 0, padding = 0;
    size_t n = 0;
    for (const char *p = body; p < end; p++) {
        if (*p == '\r' || *p == '\n' || *p == ' ' || *p == '\t') continue;
        if (*p == '=') {
            if (++padding > 2) return 0;
            continue;
        }
        const char *digit = strchr(alphabet, *p);
        if (!digit || padding) return 0;
        acc = (acc << 6) | (unsigned)(digit - alphabet);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            body[n++] = (char)(acc >> bits);
            acc &= (1u << bits) - 1;
        }
    }
    return !acc && bits == 2 * padding ? n : 0;
}

static SecIdentityRef parseIdentity(char *pem)
{
    SecCertificateRef cert = NULL;
    SecKeyRef key = NULL;
    SecIdentityRef identity = NULL;
    char *begin;
    while ((begin = strstr(pem, "-----BEGIN "))) {
        char *label = begin + 11;
        char *suffix = strstr(label, "-----");
        if (!suffix || suffix == label || suffix - label > 40) goto done;
        *suffix = 0;
        char *body = suffix + 5;
        char *end = strstr(body, "-----END ");
        size_t len = strlen(label);
        if (!end || strncmp(end + 9, label, len) || strncmp(end + 9 + len, "-----", 5))
            goto done;
        pem = end + 9 + len + 5;
        if (*pem && *pem != '\r' && *pem != '\n') goto done;
        size_t n = decode(body, end);
        if (!n) goto done;
        if (!strcmp(label, "CERTIFICATE")) {
            if (cert) continue; /* the first certificate is the leaf */
            CFDataRef bytes = CFDataCreate(NULL, (const UInt8 *)body, n);
            if (!bytes) goto done;
            cert = SecCertificateCreateWithData(NULL, bytes);
            CFRelease(bytes);
            if (!cert) goto done;
        } else if (strstr(label, "PRIVATE KEY")) {
            if (key) goto done;
            key = privateKey(label, (Slice){(const uint8_t *)body, n});
            if (!key) goto done;
        }
    }
    if (cert && key) identity = SecIdentityCreate(NULL, cert, key);
done:
    if (key) CFRelease(key);
    if (cert) CFRelease(cert);
    return identity;
}

SecIdentityRef sqCopyPEMIdentity(const char *path)
{
    size_t size;
    char *pem = sqReadPEM(path, &size);
    if (!pem) return NULL;
    SecIdentityRef identity = parseIdentity(pem);
    sqFreePEM(pem, size);
    return identity;
}
