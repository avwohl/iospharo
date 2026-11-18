/****************************************************************************
 *   PROJECT: SqueakSSL implementation for Mac OS X
 *   FILE:    sqMacSSL.c
 *   CONTENT: SSL platform functions
 *
 *   AUTHORS:  Andreas Raab (ar)
 *             Tobias Pape (topa)
 *               Hasso Plattner Institute, Potsdam, Germany
 *
 *   From OpenSmalltalk-VM / Pharo-VM.
 *   Original source: https://github.com/OpenSmalltalk/opensmalltalk-vm
 *
 *   Copyright (c) 2013 3D Immersive Collaboration Consulting, LLC.
 *   Licensed under the MIT License -- see THIRD_PARTY_LICENSES for details.
 *****************************************************************************/
#include "sq.h"
#include "SqueakSSL.h"
#include <string.h>
#include <stdarg.h>
#include <TargetConditionals.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <CommonCrypto/CommonCrypto.h>
#include <CommonCrypto/CommonKeyDerivation.h>

#import <Security/Security.h>
#import <Security/SecureTransport.h>

typedef struct sqSSL {
    int state;
    int certFlags;
    int loglevel;

    char* certName;
    char* peerName;
    char* serverName;

    SSLContextRef ctx;
    CFArrayRef certs;

    /* internal data buffer */
    char* dataBuf;
    int dataLen;
    int dataMax;

    /* external data buffer */
    char* outBuf;
    int outLen;
    int outMax;
} sqSSL;


/********************************************************************/
#pragma mark Global State
/********************************************************************/

static sqSSL** handleBuf = NULL;
static sqInt handleMax = 0;

static char* emptyString = "";

// Max lengh of a Certificate common name or DNS Host name
#define MAX_HOSTNAME_LENGTH 253


/********************************************************************/
#pragma mark Forward Declarations
/********************************************************************/

#include "pharovm/debug.h"

static int logStatus(OSStatus status, const char* restrict format, ...);
static OSStatus sqExtractPeerName(sqSSL* ssl);
static OSStatus sqGetPeerCertificates(sqSSL* ssl);
static sqSSL* sqSSLFromHandle(sqInt handle);
OSStatus sqSetupSSL(sqSSL* ssl, int isServer);

OSStatus SqueakSSLRead(SSLConnectionRef connection, void* data,
                       size_t* dataLength);

OSStatus SqueakSSLWrite(SSLConnectionRef connection, const void* data,
                        size_t* dataLength);


/********************************************************************/
#pragma mark -
#pragma mark Internal Helper
/********************************************************************/

static int logStatus(OSStatus status, const char* restrict format, ...)
{
    int ret = 0;
    char buffer[1024];

    memset(buffer, 0, sizeof(buffer));

    va_list args;
    va_start(args, format);

    CFErrorRef _e = CFErrorCreate(NULL, kCFErrorDomainOSStatus, status, NULL);
    CFStringRef _sdesc = CFErrorCopyDescription(_e);
    CFStringRef _sreas = CFErrorCopyFailureReason(_e);
    CFStringRef _sreco = CFErrorCopyRecoverySuggestion(_e);

    ret += vsprintf(buffer, format, args);

    logTrace(buffer);

    logTrace("Status (%d): %s (%s): %s\n",
                  (int)status,
                  CFStringGetCStringPtr(_sdesc, kCFStringEncodingUTF8),
                  CFStringGetCStringPtr(_sreas, kCFStringEncodingUTF8),
                  CFStringGetCStringPtr(_sreco, kCFStringEncodingUTF8));

    if (_sreco) CFRelease(_sreco);
    if (_sreas) CFRelease(_sreas);
    if (_sdesc) CFRelease(_sdesc);
    if (_e)     CFRelease(_e);

    va_end(args);

    return ret;
}

/* sqSSLFromHandle: Maps a handle to an SSL */
static sqSSL* sqSSLFromHandle(sqInt handle)
{
    return handle < handleMax ? handleBuf[handle] : NULL;
}

/********************************************************************/
#pragma mark -
#pragma mark Server identity from a PEM file
/********************************************************************/

/* Zodiac (ZdcPluginSSLSession>>certificateName:) says: "The name is the full
 * path to a .pem file".  A certName that starts with '/' is such a path.  The
 * file holds one certificate and its private key (PKCS#1 "RSA PRIVATE KEY",
 * PKCS#8 "PRIVATE KEY" or "EC PRIVATE KEY").  The code builds a PKCS#12 blob
 * in memory from the two and imports the blob with SecPKCS12Import and
 * kSecImportToMemoryOnly.  With that option the identity lives in process
 * memory only: no keychain is created, opened, searched or changed, and no
 * private Security.framework call is used.  Measured on macOS 27 (see
 * docs/ssl-pem-identity.md): the blob needs a MAC, and the key must be in a
 * pkcs8ShroudedKeyBag (an unencrypted keyBag gives no identity).
 * The password below only protects a blob that never leaves this process. */
#define SQ_PEM_PASSWORD "SqueakSSL-memory-only"
#define SQ_PEM_MAX_FILE (256 * 1024)

#define P12_MAX_BYTES (1024 * 1024)
#define P12_ITER 2048

typedef struct { uint8_t* p; size_t len, cap; int err; } pbuf;

static void pb_clear(pbuf* b)
{
    if (b->p) { memset_s(b->p, b->cap, 0, b->cap); free(b->p); }
    b->p = NULL; b->len = b->cap = 0;
}

static void pb_put(pbuf* b, const void* d, size_t n)
{
    if (b->err || n == 0) return;
    if (n > P12_MAX_BYTES || b->len > P12_MAX_BYTES - n) { b->err = 1; return; }
    if (b->len + n > b->cap) {
        size_t nc = b->cap ? b->cap : 256;
        while (nc < b->len + n) nc *= 2;
        uint8_t* np = malloc(nc);
        if (np == NULL) { b->err = 1; return; }
        if (b->len) memcpy(np, b->p, b->len);
        if (b->p) { memset_s(b->p, b->cap, 0, b->cap); free(b->p); }
        b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->len, d, n);
    b->len += n;
}

static void pb_byte(pbuf* b, uint8_t c) { pb_put(b, &c, 1); }

/* dst += tag, length, content */
static void der_tlv(pbuf* dst, uint8_t tag, const void* c, size_t n)
{
    uint8_t l[5]; int k = 0;
    pb_byte(dst, tag);
    if (n < 128) { pb_byte(dst, (uint8_t)n); }
    else {
        size_t t = n; int cnt = 0;
        while (t) { cnt++; t >>= 8; }
        l[k++] = (uint8_t)(0x80 | cnt);
        for (int i = cnt - 1; i >= 0; i--) l[k++] = (uint8_t)(n >> (8 * i));
        pb_put(dst, l, (size_t)k);
    }
    pb_put(dst, c, n);
}

/* dst += tag, length, src; src is cleared and freed */
static void der_wrap(pbuf* dst, uint8_t tag, pbuf* src)
{
    if (src->err) dst->err = 1;
    else der_tlv(dst, tag, src->p, src->len);
    pb_clear(src);
}

static void der_int(pbuf* dst, unsigned v)
{
    uint8_t c[5]; int n = 0;
    c[n++] = 0;
    for (int i = 3; i >= 0; i--) c[n++] = (uint8_t)(v >> (8 * i));
    int s = 0;
    while (s < n - 1 && c[s] == 0 && !(c[s + 1] & 0x80)) s++;
    der_tlv(dst, 0x02, c + s, (size_t)(n - s));
}

#define OIDLIT(a) a, sizeof(a)
static const uint8_t OID_data[] = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x07,0x01};
static const uint8_t OID_shroudedKeyBag[] = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x0C,0x0A,0x01,0x02};
static const uint8_t OID_certBag[] = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x0C,0x0A,0x01,0x03};
static const uint8_t OID_x509Cert[] = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x09,0x16,0x01};
static const uint8_t OID_localKeyID[] = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x09,0x15};
static const uint8_t OID_rsa[] = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x01};
static const uint8_t OID_ecPublicKey[] = {0x2A,0x86,0x48,0xCE,0x3D,0x02,0x01};
static const uint8_t OID_sha1[] = {0x2B,0x0E,0x03,0x02,0x1A};
static const uint8_t OID_pbes2[] = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x05,0x0D};
static const uint8_t OID_pbkdf2[] = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x05,0x0C};
static const uint8_t OID_hmacSHA256[] = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x02,0x09};
static const uint8_t OID_aes256cbc[] = {0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x01,0x2A};

static void der_oid(pbuf* dst, const uint8_t* o, size_t n) { der_tlv(dst, 0x06, o, n); }
static void der_null(pbuf* dst) { der_tlv(dst, 0x05, NULL, 0); }

/* ---- PEM ---- */

static int b64val(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* Finds the next PEM block at or after *pos.  Answers 1 (block found: label
 * and DER filled in, DER is malloc'd), 0 (no more blocks), -1 (malformed or
 * encrypted block). */
static int pem_next(const char* t, size_t n, size_t* pos, char* label,
                    size_t labelMax, uint8_t** der, size_t* derLen)
{
    static const char begin[] = "-----BEGIN ";
    static const char end[] = "-----END ";
    size_t i = *pos, bl = sizeof(begin) - 1, el = sizeof(end) - 1;
    while (i + bl <= n && memcmp(t + i, begin, bl) != 0) i++;
    if (i + bl > n) { *pos = n; return 0; }
    i += bl;
    size_t ls = i;
    while (i + 5 <= n && memcmp(t + i, "-----", 5) != 0) i++;
    if (i + 5 > n || i - ls >= labelMax) return -1;
    memcpy(label, t + ls, i - ls);
    label[i - ls] = 0;
    i += 5;
    uint8_t* out = malloc(n / 4 * 3 + 4);
    if (out == NULL) return -1;
    size_t o = 0; unsigned acc = 0; int bits = 0, pad = 0, lineStart = 1;
    int ok = 0;
    while (i < n) {
        char c = t[i];
        if (c == '-') {
            if (i + el <= n && memcmp(t + i, end, el) == 0) { ok = 1; break; }
            goto bad;
        }
        if (c == '\r' || c == '\n') { lineStart = 1; i++; continue; }
        if (c == ' ' || c == '\t') { i++; continue; }
        if (lineStart) {
            /* a header line such as "Proc-Type: 4,ENCRYPTED" */
            size_t j = i;
            while (j < n && t[j] != '\n' && t[j] != '\r') { if (t[j] == ':') goto bad; j++; }
            lineStart = 0;
        }
        if (c == '=') { pad++; i++; continue; }
        int v = b64val((unsigned char)c);
        if (v < 0 || pad) goto bad;
        acc = (acc << 6) | (unsigned)v; bits += 6;
        if (bits >= 8) { bits -= 8; out[o++] = (uint8_t)(acc >> bits); acc &= (1u << bits) - 1; }
        i++;
    }
    if (!ok || o == 0) goto bad;
    while (i < n && t[i] != '\n') i++;   /* skip the END line */
    *pos = i; *der = out; *derLen = o;
    return 1;
bad:
    memset_s(out, n / 4 * 3 + 4, 0, n / 4 * 3 + 4);
    free(out);
    return -1;
}

/* ---- DER reading, only what the EC key needs ---- */
static int der_read(const uint8_t* p, size_t n, uint8_t* tag, const uint8_t** c, size_t* cl, size_t* total)
{
    if (n < 2) return 0;
    *tag = p[0];
    size_t l = p[1], h = 2;
    if (l & 0x80) {
        size_t k = l & 0x7F;
        if (k == 0 || k > 4 || n < 2 + k) return 0;
        l = 0;
        for (size_t i = 0; i < k; i++) l = (l << 8) | p[2 + i];
        h = 2 + k;
    }
    if (l > n - h) return 0;
    *c = p + h; *cl = l; *total = h + l;
    return 1;
}

/* SEC1 ECPrivateKey -> PKCS#8 PrivateKeyInfo */
static int ec_to_pkcs8(const uint8_t* sec1, size_t n, pbuf* out)
{
    uint8_t tag; const uint8_t* c; size_t cl, tot;
    if (!der_read(sec1, n, &tag, &c, &cl, &tot) || tag != 0x30) return 0;
    const uint8_t* oid = NULL; size_t oidLen = 0;
    size_t off = 0;
    while (off < cl) {
        const uint8_t* ec; size_t ecl, et;
        if (!der_read(c + off, cl - off, &tag, &ec, &ecl, &et)) return 0;
        if (tag == 0xA0) {
            const uint8_t* oc; size_t ocl, ot;
            if (!der_read(ec, ecl, &tag, &oc, &ocl, &ot) || tag != 0x06) return 0;
            oid = oc; oidLen = ocl;
        }
        off += et;
    }
    if (oid == NULL) return 0;
    pbuf alg = {0};
    der_oid(&alg, OIDLIT(OID_ecPublicKey));
    der_tlv(&alg, 0x06, oid, oidLen);
    pbuf body = {0};
    der_int(&body, 0);
    der_wrap(&body, 0x30, &alg);
    der_tlv(&body, 0x04, sec1, n);
    der_wrap(out, 0x30, &body);
    return !out->err;
}

/* ---- PKCS#12 key derivation (RFC 7292 appendix B), SHA-1 ---- */
static int p12_kdf(const char* pw, const uint8_t* salt, size_t sl, int id,
                   unsigned iter, uint8_t* out, size_t outLen)
{
    enum { U = 20, V = 64 };
    uint8_t D[V], I[V * 4], A[U], B[V];
    size_t pwl = pw ? (strlen(pw) + 1) * 2 : 0;       /* BMPString + 00 00 */
    size_t sPad = sl ? ((sl + V - 1) / V) * V : 0;
    size_t pPad = pwl ? ((pwl + V - 1) / V) * V : 0;
    if (sPad + pPad > sizeof(I) || strlen(pw ? pw : "") > 30) return 0;
    memset(D, id, V);
    for (size_t i = 0; i < sPad; i++) I[i] = salt[i % sl];
    for (size_t i = 0; i < pPad; i++) {
        size_t k = i % pwl;
        I[sPad + i] = (k & 1) && k < pwl - 2 ? (uint8_t)pw[k / 2] : 0;
    }
    size_t il = sPad + pPad, done = 0;
    while (done < outLen) {
        CC_SHA1_CTX c;
        CC_SHA1_Init(&c); CC_SHA1_Update(&c, D, V); CC_SHA1_Update(&c, I, (CC_LONG)il);
        CC_SHA1_Final(A, &c);
        for (unsigned r = 1; r < iter; r++) CC_SHA1(A, U, A);
        size_t take = outLen - done < U ? outLen - done : U;
        memcpy(out + done, A, take); done += take;
        if (done >= outLen) break;
        for (size_t i = 0; i < V; i++) B[i] = A[i % U];
        for (size_t j = 0; j < il; j += V) {
            unsigned carry = 1;
            for (int k = V - 1; k >= 0; k--) {
                unsigned s = I[j + (size_t)k] + B[k] + carry;
                I[j + (size_t)k] = (uint8_t)s; carry = s >> 8;
            }
        }
    }
    memset_s(I, sizeof(I), 0, sizeof(I)); memset_s(D, sizeof(D), 0, sizeof(D));
    memset_s(A, sizeof(A), 0, sizeof(A)); memset_s(B, sizeof(B), 0, sizeof(B));
    return 1;
}

/* PKCS#8 PrivateKeyInfo -> EncryptedPrivateKeyInfo, PBES2 with
 * PBKDF2-HMAC-SHA256 and AES-256-CBC.  Measured: SecPKCS12Import with
 * kSecImportToMemoryOnly gives no identity for an unencrypted keyBag. */
static int shroud_key(const uint8_t* pk8, size_t n, const char* pw, pbuf* out)
{
    uint8_t salt[16], iv[16], key[32];
    size_t encCap = n + 32, encLen = 0;
    uint8_t* enc = malloc(encCap);
    if (enc == NULL) return 0;
    arc4random_buf(iv, sizeof(iv));
    arc4random_buf(salt, sizeof(salt));
    if (CCKeyDerivationPBKDF(kCCPBKDF2, pw, strlen(pw), salt, sizeof(salt),
                             kCCPRFHmacAlgSHA256, P12_ITER, key, sizeof(key)) != kCCSuccess) {
        free(enc); return 0;
    }
    CCCryptorStatus st = CCCrypt(kCCEncrypt, kCCAlgorithmAES, kCCOptionPKCS7Padding,
                                 key, sizeof(key), iv, pk8, n, enc, encCap, &encLen);
    memset_s(key, sizeof(key), 0, sizeof(key));
    if (st != kCCSuccess) { memset_s(enc, encCap, 0, encCap); free(enc); return 0; }
    pbuf alg = {0}, prm = {0}, kdf = {0}, kdfp = {0}, prf = {0}, encs = {0}, body = {0};
    der_oid(&alg, OIDLIT(OID_pbes2));
    der_oid(&kdf, OIDLIT(OID_pbkdf2));
    der_tlv(&kdfp, 0x04, salt, sizeof(salt));
    der_int(&kdfp, P12_ITER);
    der_oid(&prf, OIDLIT(OID_hmacSHA256)); der_null(&prf);
    der_wrap(&kdfp, 0x30, &prf);
    der_wrap(&kdf, 0x30, &kdfp);
    der_wrap(&prm, 0x30, &kdf);
    der_oid(&encs, OIDLIT(OID_aes256cbc));
    der_tlv(&encs, 0x04, iv, sizeof(iv));
    der_wrap(&prm, 0x30, &encs);
    der_wrap(&alg, 0x30, &prm);
    der_wrap(&body, 0x30, &alg);
    der_tlv(&body, 0x04, enc, encLen);
    der_wrap(out, 0x30, &body);
    memset_s(enc, encCap, 0, encCap); free(enc);
    return !out->err;
}

/* SafeBag { bagId, [0] { value }, SET { localKeyID } }; appended to dst; val is consumed.
 * For a key bag the value is the PKCS#8 DER itself, for a cert bag the CertBag. */
static void safe_bag(pbuf* dst, const uint8_t* oid, size_t oidLen, pbuf* val, const uint8_t keyId[4])
{
    pbuf bag = {0}, attrs = {0}, attr = {0}, set = {0};
    der_oid(&bag, oid, oidLen);
    der_wrap(&bag, 0xA0, val);
    der_oid(&attr, OIDLIT(OID_localKeyID));
    der_tlv(&set, 0x04, keyId, 4);
    der_wrap(&attr, 0x31, &set);
    der_wrap(&attrs, 0x30, &attr);
    der_wrap(&bag, 0x31, &attrs);
    der_wrap(dst, 0x30, &bag);
}

/* Builds the PKCS#12 blob.  On failure answers 0 and *why names the step. */
static int sq_p12_build(const char* pem, size_t pemLen, const char* pw,
                        pbuf* blob, const char** why)
{
    uint8_t* cert = NULL; size_t certLen = 0;
    uint8_t* pk8 = NULL; size_t pk8Len = 0;
    pbuf pk8buf = {0};
    size_t pos = 0;
    int r, ok = 0;
    char label[40];
    static const uint8_t keyId[4] = {1, 0, 0, 0};
    *why = "";
    for (;;) {
        uint8_t* d = NULL; size_t dl = 0;
        r = pem_next(pem, pemLen, &pos, label, sizeof(label), &d, &dl);
        if (r < 0) { *why = "malformed or encrypted PEM block"; goto done; }
        if (r == 0) break;
        if (strcmp(label, "CERTIFICATE") == 0 && cert == NULL) { cert = d; certLen = dl; }
        else if (strcmp(label, "PRIVATE KEY") == 0 && pk8 == NULL) { pk8 = d; pk8Len = dl; }
        else if (strcmp(label, "RSA PRIVATE KEY") == 0 && pk8 == NULL) {
            pbuf alg = {0}, body = {0};
            der_oid(&alg, OIDLIT(OID_rsa)); der_null(&alg);
            der_int(&body, 0);
            der_wrap(&body, 0x30, &alg);
            der_tlv(&body, 0x04, d, dl);
            der_wrap(&pk8buf, 0x30, &body);
            memset_s(d, dl, 0, dl); free(d);
            if (pk8buf.err) { *why = "out of memory"; goto done; }
            pk8 = pk8buf.p; pk8Len = pk8buf.len;
        }
        else if (strcmp(label, "EC PRIVATE KEY") == 0 && pk8 == NULL) {
            int g = ec_to_pkcs8(d, dl, &pk8buf);
            memset_s(d, dl, 0, dl); free(d);
            if (!g) { *why = "unusable EC PRIVATE KEY"; goto done; }
            pk8 = pk8buf.p; pk8Len = pk8buf.len;
        }
        else if (strcmp(label, "ENCRYPTED PRIVATE KEY") == 0) {
            memset_s(d, dl, 0, dl); free(d);
            *why = "encrypted private key is not supported"; goto done;
        }
        else { memset_s(d, dl, 0, dl); free(d); }
    }
    if (cert == NULL) { *why = "no CERTIFICATE block"; goto done; }
    if (pk8 == NULL) { *why = "no private key block"; goto done; }

    pbuf bags = {0}, pfx = {0};
    {   /* shrouded key bag */
        pbuf val = {0};
        if (!shroud_key(pk8, pk8Len, pw, &val)) { *why = "key encryption failed"; pb_clear(&val); goto done; }
        safe_bag(&bags, OIDLIT(OID_shroudedKeyBag), &val, keyId);
    }
    {   /* cert bag: [0] { CertBag } */
        pbuf cb = {0}, cv = {0}, val = {0};
        der_oid(&cb, OIDLIT(OID_x509Cert));
        der_tlv(&cv, 0x04, cert, certLen);
        der_wrap(&cb, 0xA0, &cv);
        der_wrap(&val, 0x30, &cb);
        safe_bag(&bags, OIDLIT(OID_certBag), &val, keyId);
    }
    {
        pbuf sc = {0}, oc = {0}, ex = {0}, ci = {0}, as = {0}, authSafe = {0}, asSeq = {0}, body = {0};
        der_wrap(&sc, 0x30, &bags);                      /* SafeContents */
        der_tlv(&oc, 0x04, sc.p, sc.len); pb_clear(&sc);
        der_wrap(&ex, 0xA0, &oc);
        der_oid(&ci, OIDLIT(OID_data));
        pb_put(&ci, ex.p, ex.len); pb_clear(&ex);
        der_wrap(&as, 0x30, &ci);                        /* ContentInfo */
        der_wrap(&asSeq, 0x30, &as);                     /* AuthenticatedSafe */
        {
            pbuf oc2 = {0}, ex2 = {0};
            der_oid(&authSafe, OIDLIT(OID_data));
            der_tlv(&oc2, 0x04, asSeq.p, asSeq.len);
            der_wrap(&ex2, 0xA0, &oc2);
            pb_put(&authSafe, ex2.p, ex2.len); pb_clear(&ex2);
        }
        der_int(&body, 3);
        der_wrap(&body, 0x30, &authSafe);
        {   /* MAC: required, measured: errSecDecode without it */
            uint8_t msalt[8], mkey[20], dig[CC_SHA1_DIGEST_LENGTH];
            arc4random_buf(msalt, sizeof(msalt));
            if (!p12_kdf(pw, msalt, sizeof(msalt), 3, P12_ITER, mkey, 20)) { *why = "mac key"; pb_clear(&asSeq); pb_clear(&body); goto done; }
            CCHmac(kCCHmacAlgSHA1, mkey, 20, asSeq.p, asSeq.len, dig);
            memset_s(mkey, sizeof(mkey), 0, sizeof(mkey));
            pbuf mac = {0}, di = {0}, ai = {0};
            der_oid(&ai, OIDLIT(OID_sha1)); der_null(&ai);
            der_wrap(&di, 0x30, &ai);
            der_tlv(&di, 0x04, dig, sizeof(dig));
            der_wrap(&mac, 0x30, &di);
            der_tlv(&mac, 0x04, msalt, sizeof(msalt));
            der_int(&mac, P12_ITER);
            der_wrap(&body, 0x30, &mac);
        }
        pb_clear(&asSeq);
        der_wrap(&pfx, 0x30, &body);
    }
    if (pfx.err) { *why = "out of memory"; pb_clear(&pfx); goto done; }
    *blob = pfx;
    ok = 1;
done:
    if (cert) { memset_s(cert, certLen, 0, certLen); free(cert); }
    if (pk8 && pk8 != pk8buf.p) { memset_s(pk8, pk8Len, 0, pk8Len); free(pk8); }
    pb_clear(&pk8buf);
    return ok;
}

static void sqPemLog(const sqSSL* ssl, const char* fmt, ...)
    __attribute__((format(printf, 2, 3)));
static void sqPemLog(const sqSSL* ssl, const char* fmt, ...)
{
    if (ssl->loglevel <= 0) return;
    va_list args;
    va_start(args, fmt);
    fprintf(stderr, "SqueakSSL: ");
    vfprintf(stderr, fmt, args);
    fputc('\n', stderr);
    va_end(args);
}

/* Reads a regular file of at most SQ_PEM_MAX_FILE bytes into a new buffer. */
static char* sqReadPemFile(const sqSSL* ssl, const char* path, size_t* len)
{
    struct stat sb;
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        sqPemLog(ssl, "certificate file %s: %s", path, strerror(errno));
        return NULL;
    }
    if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size <= 0
        || sb.st_size > SQ_PEM_MAX_FILE) {
        sqPemLog(ssl, "certificate file %s is not a regular file of 1 to %d bytes",
                 path, SQ_PEM_MAX_FILE);
        close(fd);
        return NULL;
    }
    char* buf = malloc((size_t)sb.st_size);
    size_t got = 0;
    while (buf != NULL && got < (size_t)sb.st_size) {
        ssize_t r = read(fd, buf + got, (size_t)sb.st_size - got);
        if (r <= 0) { memset_s(buf, (size_t)sb.st_size, 0, (size_t)sb.st_size); free(buf); buf = NULL; }
        else got += (size_t)r;
    }
    close(fd);
    if (buf == NULL) sqPemLog(ssl, "certificate file %s: read failed", path);
    *len = got;
    return buf;
}

#if defined(__MAC_15_0) || defined(__IPHONE_18_0)
# define SQ_HAVE_MEMORY_ONLY_IMPORT 1
#endif

/* Answers noErr and a retained SecIdentityRef (the caller releases it), or an
 * error.  There is no fall back to a keychain. */
static OSStatus sqIdentityFromPemFile(const sqSSL* ssl, const char* path,
                                      SecIdentityRef* identityOut)
{
    *identityOut = NULL;
#ifdef SQ_HAVE_MEMORY_ONLY_IMPORT
    if (__builtin_available(macOS 15.0, iOS 18.0, macCatalyst 18.0, *)) {
        size_t pemLen = 0;
        char* pem = sqReadPemFile(ssl, path, &pemLen);
        if (pem == NULL) return errSecIO;
        pbuf blob = {0};
        const char* why = "";
        int built = sq_p12_build(pem, pemLen, SQ_PEM_PASSWORD, &blob, &why);
        memset_s(pem, pemLen, 0, pemLen);
        free(pem);
        if (!built) {
            sqPemLog(ssl, "certificate file %s: %s", path, why);
            pb_clear(&blob);
            return errSecDecode;
        }
        OSStatus status = errSecAllocate;
        CFMutableDataRef data = CFDataCreateMutable(kCFAllocatorDefault, (CFIndex)blob.len);
        CFStringRef pw = CFStringCreateWithCString(kCFAllocatorDefault, SQ_PEM_PASSWORD, kCFStringEncodingUTF8);
        const void* keys[2] = { kSecImportExportPassphrase, kSecImportToMemoryOnly };
        const void* vals[2] = { pw, kCFBooleanTrue };
        CFDictionaryRef options = pw == NULL ? NULL
            : CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 2,
                                 &kCFTypeDictionaryKeyCallBacks,
                                 &kCFTypeDictionaryValueCallBacks);
        if (data != NULL && options != NULL) {
            CFDataAppendBytes(data, blob.p, (CFIndex)blob.len);
            CFArrayRef items = NULL;
            status = SecPKCS12Import(data, options, &items);
            if (status != noErr) {
                logStatus(status, "SecPKCS12Import failed");
                sqPemLog(ssl, "certificate file %s: SecPKCS12Import status %d", path, (int)status);
            } else {
                SecIdentityRef identity = NULL;
                if (items != NULL && CFArrayGetCount(items) > 0) {
                    CFDictionaryRef item = CFArrayGetValueAtIndex(items, 0);
                    identity = (SecIdentityRef)CFDictionaryGetValue(item, kSecImportItemIdentity);
                }
                if (identity == NULL) {
                    sqPemLog(ssl, "certificate file %s: no identity (key does not match the certificate?)", path);
                    status = errSecItemNotFound;
                } else {
                    CFRetain(identity);
                    *identityOut = identity;
                }
            }
            if (items != NULL) CFRelease(items);
        }
        if (data != NULL) {
            UInt8* bytes = CFDataGetMutableBytePtr(data);
            if (bytes != NULL) memset_s(bytes, (size_t)CFDataGetLength(data), 0, (size_t)CFDataGetLength(data));
            CFRelease(data);
        }
        if (options != NULL) CFRelease(options);
        if (pw != NULL) CFRelease(pw);
        pb_clear(&blob);
        return status;
    }
#endif
    sqPemLog(ssl, "certificate file %s: a PEM file needs SecPKCS12Import with "
             "kSecImportToMemoryOnly (macOS 15, iOS 18); there is no keychain fall back", path);
    return errSecUnimplemented;
}

/* Gives the identity to the context; consumes the caller's reference. */
static OSStatus sqSetIdentity(sqSSL* ssl, SecIdentityRef identity)
{
    CFArrayRef certs = CFArrayCreate(kCFAllocatorDefault, (const void**)&identity, 1, &kCFTypeArrayCallBacks);
    CFRelease(identity);
    if (certs == NULL)
        return SQSSL_GENERIC_ERROR;
    OSStatus status = SSLSetCertificate(ssl->ctx, certs);
    CFRelease(certs);
    if (status != noErr)
        logStatus(status, "SSLSetCertificate failed");
    return status;
}

/* sqSetupSSL: Common SSL setup task */
OSStatus sqSetupSSL(sqSSL* ssl, int isServer)
{
    OSStatus status = noErr;

    logTrace("sqSetupSSL: Setting up new context\n");
    /* Create the new context */
#if MAC_OS_X_VERSION_MAX_ALLOWED >= 1080
    ssl->ctx = SSLCreateContext(NULL,
                                isServer ?  kSSLServerSide : kSSLClientSide,
                                kSSLStreamType);
#else
    status = SSLNewContext(isServer, &ssl->ctx);
    if (status != noErr) {
        logStatus(status, "SSLNewContext failed");
        return status;
    }
#endif // MAC_OS_X_VERSION_MAX_ALLOWED >= 1080

    /* Set the connection ref */
    status = SSLSetConnection(ssl->ctx, ssl);
    if (status != noErr) {
        logStatus(status, "SSLSetConnection failed");
        return status;
    }

    /* Set up the read/write functions */
    status = SSLSetIOFuncs(ssl->ctx, SqueakSSLRead, SqueakSSLWrite);
    if (status != noErr) {
        logStatus(status, "SSLSetIOFuncs failed");
        return status;
    }

#if MAC_OS_X_VERSION_MAX_ALLOWED >= 1080
    /* At least TLS 1 */
    status = SSLSetProtocolVersionMin(ssl->ctx, kTLSProtocol1);
#else
    /* Prefer TLS 1 */
    status = SSLSetProtocolVersionEnabled(ssl->ctx, kTLSProtocol1, true);
#endif // MAC_OS_X_VERSION_MAX_ALLOWED >= 1080
    if (status != noErr) {
        logStatus(status, "SSLSetProtocolVersion{Min,Enabled} failed");
        return status;
    }


#if MAC_OS_X_VERSION_MAX_ALLOWED >= 1080
    /* Disable cert verification since we do that ourselves */
    status = SSLSetSessionOption(ssl->ctx,
                                 isServer
                                    ? kSSLSessionOptionBreakOnClientAuth
                                    : kSSLSessionOptionBreakOnServerAuth,
                                 true);
    if (status != noErr) {
        logStatus(status, "kSSLSessionOptionBreakOn*Auth failed");
        return status;
    }
#else
    /* Disable cert verification since we do that ourselves */
    status = SSLSetEnableCertVerify(ssl->ctx, false);
    if (status != noErr) {
        logStatus(status, "SSLSetEnableCertVerify failed");
        return status;
    }
#endif // MAC_OS_X_VERSION_MAX_ALLOWED >= 1080
    if (&SSLSetSessionOption != NULL) {
        status = SSLSetSessionOption(ssl->ctx, kSSLSessionOptionSendOneByteRecord,true);
        if (status != noErr) {
            logStatus(status, "kSSLSessionOptionSendOneByteRecord*Auth failed");
            return status;
        }
    }

    if (ssl->serverName) {
        /* Try for SNI */
#if !(MAC_OS_X_VERSION_MAX_ALLOWED >= 1070)
        status = SSLSetPeerDomainName(ssl->ctx, ssl->serverName,
                                      strlen(ssl->serverName));
#else
        status = SSLSetPeerDomainName(ssl->ctx, ssl->serverName,
                                      strnlen(ssl->serverName, MAX_HOSTNAME_LENGTH - 1));
#endif // MAC_OS_X_VERSION_MAX_ALLOWED >= 1070
        if (status != noErr) {
            logStatus(status, "SSLSetPeerDomainName failed");
            return status;
        }
    }

    if (ssl->certName && ssl->certName[0] == '/') {
        /* An absolute path is a .pem file with certificate and key. */
        SecIdentityRef pemIdentity = NULL;
        status = sqIdentityFromPemFile(ssl, ssl->certName, &pemIdentity);
        if (status != noErr)
            return status;
        return sqSetIdentity(ssl, pemIdentity);
    }

    if (ssl->certName) {
        CFStringRef certName = CFStringCreateWithCString(kCFAllocatorDefault, ssl->certName, kCFStringEncodingASCII);
        if (certName == NULL)
            return SQSSL_GENERIC_ERROR;
        CFMutableDictionaryRef query = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        if (query == NULL) {
            CFRelease(certName);
            return SQSSL_GENERIC_ERROR;
        }
        CFDictionarySetValue(query, kSecMatchLimit, kSecMatchLimitOne);
        CFDictionarySetValue(query, kSecReturnRef, kCFBooleanTrue);
        CFDictionarySetValue(query, kSecClass, kSecClassIdentity);
#if TARGET_OS_OSX && !TARGET_OS_MACCATALYST
        CFDictionarySetValue(query, kSecMatchSubjectWholeString, certName);
#endif
        CFDictionarySetValue(query, kSecMatchValidOnDate, kCFNull);
        CFRelease(certName);
        SecIdentityRef identity;
        status = SecItemCopyMatching(query, (CFTypeRef*) &identity);
        CFRelease(query);
        if (status != noErr) {
            logStatus(status, status == errSecItemNotFound ? "SecItemCopyMatching had no results" : "SecItemCopyMatching failed");
            return status;
        }
        CFArrayRef certs = CFArrayCreate(kCFAllocatorDefault, (const void **)&identity, 1, &kCFTypeArrayCallBacks);
        CFRelease(identity);
        if (certs == NULL)
            return SQSSL_GENERIC_ERROR;
        status = SSLSetCertificate(ssl->ctx, certs);
        CFRelease(certs);
        if (status != noErr) {
            logStatus(status, "SSLSetCertificate failed");
            return status;
        }
    }

    return status;
}

/* sqExtractPeerName: Extract a copy of the first common name from the
                      certificate obtained in a handshake
 */
static OSStatus sqExtractPeerName(sqSSL* ssl)
{
    OSStatus status = noErr;
    if (CFArrayGetCount(ssl->certs) <= 0) {
        // No cert -> no peer name available
        return status;
    }

    if (ssl->peerName) {
        free(ssl->peerName);
        ssl->peerName = NULL;
    }

    if (ssl->certFlags == SQSSL_OK && ssl->serverName != NULL) {
        // The certificate was already deemed OK by the trust evaulation.
        // This includes matching anything like CN, sAN, or wildcard certs.
        // Therefore, we _copy_ the server name to the peer name such
        // that a match or equality comparison on the Smalltalk side wont
        // fail, which is correct.
#if !(MAC_OS_X_VERSION_MAX_ALLOWED >= 1070)
        ssl->peerName = strdup(ssl->serverName);
#else
        ssl->peerName = strndup(ssl->serverName, MAX_HOSTNAME_LENGTH);
#endif
    } else {
        // Either the cert was not ok OR we weren't given a server name.
        // In the former case, the Smalltalk code typically bails early but
        // copying over the CN does not hurt. In the latter case, we can just
        // guess the users' intention and fall back to the legacy behavior:
        // copying the peername no matter what.
        char peerName[MAX_HOSTNAME_LENGTH + 1];
        CFStringRef cfName = NULL;
        SecCertificateRef cert = (SecCertificateRef)CFArrayGetValueAtIndex(ssl->certs, 0);
        status = SecCertificateCopyCommonName(cert, &cfName);
        if (status == noErr) {
            CFStringGetCString(cfName, peerName, sizeof(peerName), kCFStringEncodingUTF8);
#if !(MAC_OS_X_VERSION_MAX_ALLOWED >= 1070)
            ssl->peerName = strdup(peerName);
#else
            ssl->peerName = strndup(peerName, MAX_HOSTNAME_LENGTH);
#endif
            CFRelease(cfName);
        }
    }
    return status;
}

/* sqGetPeerCertificates: Copy certificates sent for subsequent processing.
 */
static OSStatus sqGetPeerCertificates(sqSSL* ssl)
{
    OSStatus status = noErr;
    SecTrustRef trust = {0};
    CFIndex certCount = 0;
    status = SSLCopyPeerTrust(ssl->ctx, &trust);
    if (status != noErr) {
        return status;
    }
    if (trust == NULL) {
        return -1;
    }
    certCount = SecTrustGetCertificateCount(trust);
    CFMutableArrayRef ca = CFArrayCreateMutable(kCFAllocatorDefault,
                                                certCount,
                                                &kCFTypeArrayCallBacks);
    if (ca == NULL) {
        return errSecAllocate;
    } else {
        for (CFIndex i = 0; i < certCount; i++) {
            CFArrayAppendValue(ca, SecTrustGetCertificateAtIndex(trust, i));
        }
        ssl->certs = ca;
    }
    CFRelease(trust);
    return status;
}


/* sqVerifyCert: Verify the validity of the remote certificate */
static OSStatus sqVerifyCert(sqSSL *ssl, int isServer)
{

    OSStatus status = noErr;
    SecTrustRef trust = {0};
    SecTrustResultType trust_eval = 0;

    ssl->certFlags = SQSSL_NO_CERTIFICATE;
    status = SSLCopyPeerTrust(ssl->ctx, &trust);
    if (trust == NULL || status != noErr){
        logStatus(status, "sqConnectSSL: SSLCopyPeerTrust");
        return SQSSL_GENERIC_ERROR;
    }
    /* <rant>
     * Apple can't be bothered to return something more detailed than
     * 'maaaybe that worked', although their own api would like more detailed
     * results (sslCrypto.c:tls_verify_peer_cert). But noooooo, sslVerifyCertChain
     * also just calls SecTrustEvaluate() and meaningfully asks (in the 10.12 version)
       "
             Do we really need to return things like:
                     errSSLNoRootCert
                     errSSLUnknownRootCert
                     errSSLCertExpired
                     errSSLCertNotYetValid
                     errSSLHostNameMismatch
             for our client to see what went wrong, or should we just always
             return
                     errSSLXCertChainInvalid
             when something is wrong?
       "
     * Yes, Apple, that would be _extremely_ helpful >:(.
     * </rant>
     *
     * Since we only have yes/no/maybe, we cannot return specific reasons here.
     */
    status = SecTrustEvaluate(trust, &trust_eval);
    CFRelease(trust);
    if(status != noErr) {
        logStatus(status, "sqConnectSSL: SecTrustEvaluate");
        return status;
    }
    switch (trust_eval) {
        case kSecTrustResultUnspecified:
        case kSecTrustResultProceed:
            ssl->certFlags = 0; // OK
            break;
        case kSecTrustResultRecoverableTrustFailure:
            // Maybe: Expired, untrusted root, ... but we don't know
            ssl->certFlags = SQSSL_OTHER_ISSUE;
            break;
        default:
            // Fatal
            ssl->certFlags = SQSSL_NO_CERTIFICATE;
            break;
    }
    return status;
}

#pragma mark -
#pragma mark Callbacks

/********************************************************************/
/********************************************************************/
/********************************************************************/

/* SqueakSSLRead: Custom read function for Secure Transport */
OSStatus SqueakSSLRead(SSLConnectionRef connection, void* data,
                       size_t* dataLength)
{
    sqSSL* ssl = (sqSSL*)connection;
    size_t sz = *dataLength;

    logTrace("SqueakSSLRead: Requesting %d bytes, having %d bytes\n",
              (int)sz, ssl->dataLen);

    if (ssl->dataLen < sz) {
        sz = ssl->dataLen;
    }
    memcpy(data, ssl->dataBuf, sz);

    /* Did we have enough data? */
    if (sz == *dataLength) {
        /* Adjust read buffer */
        memmove(ssl->dataBuf, ssl->dataBuf+sz, ssl->dataLen - sz);
        ssl->dataLen -= sz;
        *dataLength = sz;
        return noErr;
    }

    /* We consumed sz bytes but didn't have enough — shift remainder */
    ssl->dataLen -= sz;
    if (ssl->dataLen > 0) {
        memmove(ssl->dataBuf, ssl->dataBuf + sz, ssl->dataLen);
    }
    *dataLength = sz;
    return errSSLWouldBlock;
}

/* SqueakSSLWrite: Custom write function for Secure Transport */
OSStatus SqueakSSLWrite(SSLConnectionRef connection, const void* data,
                        size_t* dataLength)
{
    sqSSL* ssl = (sqSSL*)connection;
    size_t sz = ssl->outMax - ssl->outLen;

    logTrace("SqueakSSLWrite: Writing %d bytes, having %d free\n",
              (int)*dataLength, (int)sz);
    if (sz == 0) {
        *dataLength = 0;
        return errSSLWouldBlock;
    }

    if (*dataLength < sz) {
        sz = *dataLength;
    }
    memcpy(ssl->outBuf + ssl->outLen, data, sz);
    ssl->outLen += sz;
    *dataLength = sz;
    return noErr;
}

/********************************************************************/
#pragma mark -
#pragma mark Plugin Interface
/********************************************************************/

/* sqCreateSSL: Creates a new SSL instance.
        Arguments: None.
        Returns: SSL handle.
*/
sqInt sqCreateSSL(void)
{
    sqInt handle = 0;
    sqSSL* ssl = NULL;


    ssl = calloc(1, sizeof(sqSSL));
    ssl->loglevel = 0;

    /* Find a free handle */
    for (handle = 1; handle < handleMax; handle++) {
        if (handleBuf[handle] == NULL) {
            break;
        }
    }

    if (handle >= handleMax) {
        const int delta = 100;
        /* Resize the handle buffer */
        handleBuf = (sqSSL**)realloc(handleBuf,
                                     (handleMax + delta) * sizeof(sqSSL*));
        for (int i = handleMax; i < handleMax + delta; i++) {
            handleBuf[i] = NULL;
        }
        handleMax += delta;
    }
    handleBuf[handle] = ssl;
    return handle;
}

/* sqDestroySSL: Destroys an SSL instance.
        Arguments:
                handle - the SSL handle
        Returns: Non-zero if successful.
*/
sqInt sqDestroySSL(sqInt handle)
{
    sqSSL* ssl = sqSSLFromHandle(handle);
    if (ssl == NULL) {
        return 0;
    }

    if (ssl->ctx) {
#if MAC_OS_X_VERSION_MAX_ALLOWED >= 1080
        CFRelease(ssl->ctx);
#else
        SSLDisposeContext(ssl->ctx);
#endif // MAC_OS_X_VERSION_MAX_ALLOWED >= 1080
    }

    if (ssl->certName) {
        free(ssl->certName);
        ssl->certName = NULL;
    }
    if (ssl->peerName) {
        free(ssl->peerName);
        ssl->peerName = NULL;
    }
    if (ssl->serverName) {
        free(ssl->serverName);
        ssl->serverName = NULL;
    }

    free(ssl);
    handleBuf[handle] = NULL;
    return 1;
}

/* sqConnectSSL: Start/continue an SSL client handshake.
        Arguments:
                handle - the SSL handle
                srcBuf - the input token sent by the remote peer
                srcLen - the size of the input token
                dstBuf - the output buffer for a new token
                dstLen - the size of the output buffer
        Returns: The size of the output token or an error code.
*/
sqInt sqConnectSSL(sqInt handle, char* srcBuf, sqInt srcLen, char* dstBuf,
                   sqInt dstLen)
{
    OSStatus status;
    sqSSL* ssl = sqSSLFromHandle(handle);

#ifdef DEBUG
    fprintf(stderr, "[SSL] sqConnectSSL: ssl=%p state=%d srcLen=%d\n",
            (void*)ssl, ssl ? ssl->state : -1, (int)srcLen);
#endif

    /* Verify state of session */
    if (ssl == NULL
        || (ssl->state != SQSSL_UNUSED && ssl->state != SQSSL_CONNECTING)) {
        return SQSSL_INVALID_STATE;
    }

    /* Set up the output buffer */
    ssl->outBuf = dstBuf;
    ssl->outLen = 0;
    ssl->outMax = dstLen;

    if (ssl->dataLen + srcLen > ssl->dataMax) {
        /* resize the data buffer */
        ssl->dataMax += (srcLen < 4096) ? (4096) : (srcLen + 1024);
        ssl->dataBuf = realloc(ssl->dataBuf, ssl->dataMax);
        if (!ssl->dataBuf) {
            return SQSSL_OUT_OF_MEMORY;
        }
    }
    logTrace("sqConnectSSL: input token %" PRIdSQINT " bytes\n", srcLen);
    memcpy(ssl->dataBuf + ssl->dataLen, srcBuf, srcLen);
    ssl->dataLen += srcLen;

    /* Establish initial connection */
    if (ssl->state == SQSSL_UNUSED) {
        ssl->state = SQSSL_CONNECTING;
        logTrace("sqConnectSSL: Setting up SSL\n");
        status = sqSetupSSL(ssl, 0);
        if (status != noErr) {
            return SQSSL_GENERIC_ERROR;
        }
    }

    status = SSLHandshake(ssl->ctx);
#ifdef DEBUG
    fprintf(stderr, "[SSL] SSLHandshake returned %d (dataLen=%d outLen=%d)\n",
            (int)status, ssl->dataLen, ssl->outLen);
#endif
#if MAC_OS_X_VERSION_MAX_ALLOWED >= 1080
    if (status == errSSLServerAuthCompleted) {
#ifdef DEBUG
        fprintf(stderr, "[SSL] Server auth completed, verifying cert\n");
#endif
        OSStatus secStatus = sqVerifyCert(ssl, true);
        if(secStatus != noErr) {
#ifdef DEBUG
            fprintf(stderr, "[SSL] sqVerifyCert failed: %d\n", (int)secStatus);
#endif
            // we should but currently _cannot_ return here.
            // return SQSSL_GENERIC_ERROR;
        }
        // Continue Handshake
        status = SSLHandshake(ssl->ctx);
#ifdef DEBUG
        fprintf(stderr, "[SSL] SSLHandshake(2) returned %d (dataLen=%d outLen=%d)\n",
                (int)status, ssl->dataLen, ssl->outLen);
#endif
    }
#endif // MAC_OS_X_VERSION_MAX_ALLOWED >= 1080
    if (status == errSSLWouldBlock) {
        /* Return token to caller */
#ifdef DEBUG
        fprintf(stderr, "[SSL] WouldBlock, produced %d token bytes\n", ssl->outLen);
#endif
        return ssl->outLen ? ssl->outLen : SQSSL_NEED_MORE_DATA;
    } else if (status != noErr) {
#ifdef DEBUG
        fprintf(stderr, "[SSL] SSLHandshake FAILED: %d\n", (int)status);
#endif
        logStatus(status, "sqConnectSSL: SSLHandshake");
        return SQSSL_GENERIC_ERROR;
    }
    ssl->state = SQSSL_CONNECTED;
#ifdef DEBUG
    fprintf(stderr, "[SSL] CONNECTED!\n");
#endif

    /* Extract the peer name from the cert */
    status = sqGetPeerCertificates(ssl);
    if (status == noErr) {
        sqExtractPeerName(ssl);
    }
    return SQSSL_OK;
}

/* sqAcceptSSL: Start/continue an SSL server handshake.
        Arguments:
                handle - the SSL handle
                srcBuf - the input token sent by the remote peer
                srcLen - the size of the input token
                dstBuf - the output buffer for a new token
                dstLen - the size of the output buffer
        Returns: The size of the output token or an error code.
*/
sqInt sqAcceptSSL(sqInt handle, char* srcBuf, sqInt srcLen, char* dstBuf,
                  sqInt dstLen)
{
    OSStatus status = noErr;
    sqSSL* ssl = sqSSLFromHandle(handle);

    /* Verify state of session */
    if (ssl == NULL
        || (ssl->state != SQSSL_UNUSED && ssl->state != SQSSL_ACCEPTING)) {
        return SQSSL_INVALID_STATE;
    }

    /* Set up the output buffer */
    ssl->outBuf = dstBuf;
    ssl->outLen = 0;
    ssl->outMax = dstLen;

    if (ssl->dataLen + srcLen > ssl->dataMax) {
        /* resize the data buffer */
        ssl->dataMax += (srcLen < 4096) ? (4096) : (srcLen + 1024);
        ssl->dataBuf = realloc(ssl->dataBuf, ssl->dataMax);
        if (!ssl->dataBuf) {
            return SQSSL_OUT_OF_MEMORY;
        }
    }
    logTrace("sqConnectSSL: input token %" PRIdSQINT " bytes\n", srcLen);
    memcpy(ssl->dataBuf + ssl->dataLen, srcBuf, srcLen);
    ssl->dataLen += srcLen;

    /* Establish initial connection */
    if (ssl->state == SQSSL_UNUSED) {
        ssl->state = SQSSL_ACCEPTING;
        logTrace("sqAcceptSSL: Setting up SSL\n");
        status = sqSetupSSL(ssl, 1);
        if (status != noErr) {
            return SQSSL_GENERIC_ERROR;
        }
        logTrace("sqAcceptSSL: setting accept state\n");
    }

    status = SSLHandshake(ssl->ctx);
    if (status == errSSLWouldBlock) {
        /* Return token to caller */
        return ssl->outLen ? ssl->outLen : SQSSL_NEED_MORE_DATA;
    }
    if (status != noErr) {
        logTrace("sqConnectSSL: SSLHandshake returned %d\n", (int)status);
        return SQSSL_GENERIC_ERROR;
    }
    /* We are connected. Verify the cert. */
    ssl->state = SQSSL_CONNECTED;
    return ssl->outLen;
}

/* sqEncryptSSL: Encrypt data for SSL transmission.
        Arguments:
                handle - the SSL handle
                srcBuf - the unencrypted input data
                srcLen - the size of the input data
                dstBuf - the output buffer for the encrypted contents
                dstLen - the size of the output buffer
        Returns: The size of the output generated or an error code.
*/
sqInt sqEncryptSSL(sqInt handle, char* srcBuf, sqInt srcLen, char* dstBuf,
                   sqInt dstLen)
{
    size_t nbytes = 0;
    OSStatus status = noErr;
    sqSSL* ssl = sqSSLFromHandle(handle);

    if (ssl == NULL || ssl->state != SQSSL_CONNECTED) {
        return SQSSL_INVALID_STATE;
    }

    /* Set up the output buffer */
    ssl->outBuf = dstBuf;
    ssl->outLen = 0;
    ssl->outMax = dstLen;

    status = SSLWrite(ssl->ctx, srcBuf, srcLen, &nbytes);
    if (nbytes != srcLen) {
        return SQSSL_GENERIC_ERROR;
    }
    if (status == errSSLWouldBlock || status == noErr
        || status == errSSLClosedGraceful) {
        return ssl->outLen;
    }
#ifdef DEBUG
    fprintf(stderr, "[SSL] SSLWrite FAILED: %d\n", (int)status);
#endif
    logStatus(status, "sqDecryptSSL: SSLWrite");
    return SQSSL_GENERIC_ERROR;
}

/* sqDecryptSSL: Decrypt data for SSL transmission.
        Arguments:
                handle - the SSL handle
                srcBuf - the encrypted input data
                srcLen - the size of the input data
                dstBuf - the output buffer for the decrypted contents
                dstLen - the size of the output buffer
        Returns: The size of the output generated or an error code.
*/
sqInt sqDecryptSSL(sqInt handle, char* srcBuf, sqInt srcLen, char* dstBuf,
                   sqInt dstLen)
{
    size_t nbytes = 0;
    OSStatus status = noErr;
    sqSSL* ssl = sqSSLFromHandle(handle);

    if (ssl == NULL || ssl->state != SQSSL_CONNECTED) {
        return SQSSL_INVALID_STATE;
    }

    if (ssl->dataLen + srcLen > ssl->dataMax) {
        /* resize the read buffer */
        ssl->dataMax += (srcLen < 4096) ? (4096) : (srcLen + 1024);
        ssl->dataBuf = realloc(ssl->dataBuf, ssl->dataMax);
        if (!ssl->dataBuf) {
            return SQSSL_OUT_OF_MEMORY;
        }
    }
    memcpy(ssl->dataBuf + ssl->dataLen, srcBuf, srcLen);
    ssl->dataLen += srcLen;

    status = SSLRead(ssl->ctx, dstBuf, dstLen, &nbytes);
    if (status == errSSLWouldBlock || status == noErr
        || status == errSSLClosedGraceful) {
        return nbytes;
    }
#ifdef DEBUG
    fprintf(stderr, "[SSL] SSLRead FAILED: %d\n", (int)status);
#endif
    logStatus(status, "sqDecryptSSL: SSLRead");
    return SQSSL_GENERIC_ERROR;
}

/* sqGetStringPropertySSL: Retrieve a string property from SSL.
        Arguments:
                handle - the ssl handle
                propID - the property id to retrieve
        Returns: The string value of the property.
*/
char* sqGetStringPropertySSL(sqInt handle, int propID)
{
    sqSSL* ssl = sqSSLFromHandle(handle);

    if (ssl == NULL) {
        return NULL;
    }

    switch (propID) {
    case SQSSL_PROP_PEERNAME:	return ssl->peerName ? ssl->peerName : emptyString;
    case SQSSL_PROP_CERTNAME:   return ssl->certName;
    case SQSSL_PROP_SERVERNAME: return ssl->serverName;
    default:
        logTrace("sqGetStringPropertySSL: Unknown property ID %d\n", propID);
        return NULL;
    }
    return NULL;
}

/* sqSetStringPropertySSL: Set a string property in SSL.
        Arguments:
                handle - the ssl handle
                propID - the property id to retrieve
                propName - the property string
                propLen  - the length of the property string
        Returns: Non-zero if successful.
*/
sqInt sqSetStringPropertySSL(sqInt handle, int propID, char* propName,
                             sqInt propLen)
{
    sqSSL* ssl = sqSSLFromHandle(handle);
    char* property = NULL;

    if (ssl == NULL) return 0;

    if (propLen) {
        property = malloc(propLen + 1);
        memcpy(property, propName, propLen);
        property[propLen] = '\0';
    }

    logTrace("sqSetStringPropertySSL(%d): %s\n",
              propID, property ? property : "(null)");

    switch(propID) {
    case SQSSL_PROP_CERTNAME:
        if (ssl->certName) {
            free(ssl->certName);
        }
        ssl->certName = property;
        break;
    case SQSSL_PROP_SERVERNAME:
        if (ssl->serverName) {
            free(ssl->serverName);
        }
        ssl->serverName = property;
        break;
    default:
        if (property) {
            free(property);
        }
        logTrace("sqSetStringPropertySSL: Unknown property ID %d\n", propID);
        return 0;
    }
    return 1;
}

/* sqGetIntPropertySSL: Retrieve an integer property from SSL.
        Arguments:
                handle - the ssl handle
                propID - the property id to retrieve
        Returns: The integer value of the property.
*/
sqInt sqGetIntPropertySSL(sqInt handle, sqInt propID)
{
    sqSSL* ssl = sqSSLFromHandle(handle);

    if (ssl == NULL) {
        return 0;
    }

    switch(propID) {
    case SQSSL_PROP_SSLSTATE:  return ssl->state;
    case SQSSL_PROP_CERTSTATE: return ssl->certFlags;
    case SQSSL_PROP_VERSION:   return SQSSL_VERSION;
    case SQSSL_PROP_LOGLEVEL:  return ssl->loglevel;
    default:
        logTrace("sqGetIntPropertySSL: Unknown property ID %" PRIdSQINT "\n", propID);
        return 0;
    }
    return 0;
}

/* sqSetIntPropertySSL: Set an integer property in SSL.
        Arguments:
                handle - the ssl handle
                propID - the property id to retrieve
                propValue - the property value
        Returns: Non-zero if successful.
*/
sqInt sqSetIntPropertySSL(sqInt handle, sqInt propID, sqInt propValue)
{
    sqSSL* ssl = sqSSLFromHandle(handle);
    if (ssl == NULL) {
        return 0;
    }

    switch(propID) {
    case SQSSL_PROP_SSLSTATE:  // falltrough
    case SQSSL_PROP_CERTSTATE: // falltrough
    case SQSSL_PROP_VERSION:
        logTrace("sqSetIntPropertySSL: property is readonly %" PRIdSQINT "\n", propID);
        break;
    case SQSSL_PROP_LOGLEVEL:
        ssl->loglevel = (int)propValue;
        break;
    default:
        logTrace("sqSetIntPropertySSL: Unknown property ID %" PRIdSQINT "\n", propID);
        return 0;
    }
    return 1;
}
