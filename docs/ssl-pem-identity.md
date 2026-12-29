# Serving HTTPS from a PEM file

Pass the absolute path of a PEM file to `ZnSecureServer>>certificate:`.
Use a regular file of at most 256 KiB containing a leaf certificate and its
matching unencrypted private key. The server reads them when accepting a
connection. If setup fails, the plugin returns `SQSSL_GENERIC_ERROR` and
the handle can retry with a corrected path. Neither backend asks for a
password. The plugin clears its temporary file buffer after parsing.

- On Apple platforms, SqueakSSL creates a [SecIdentity](https://developer.apple.com/documentation/security/secidentitycreate(_:_:_:))
  directly from the certificate and key. An absolute server path never
  falls back to a keychain search. Other certificate names keep their
  existing lookup behavior. CMake checks the SDK for a public declaration
  of `SecIdentityCreate`. A build without it rejects server PEM paths.
- Apple uses the first certificate only. The reader accepts RSA PKCS#1
  and EC SEC1 keys, including keys wrapped in PKCS#8. EC keys need an
  uncompressed public point. The reader converts that point and scalar
  to [Apple's external key format](https://developer.apple.com/documentation/security/seckeycopyexternalrepresentation(_:_:)).
- The OpenSSL backend reads the PEM once and [installs the pair and chain](https://docs.openssl.org/master/man3/SSL_CTX_use_certificate/)
  on the individual connection. The platform's normal key policy applies.

## Native tests

Build with `PHARO_WITH_CRYPTO=ON` and run the following from the repository
root. Use the path to your build tree and have the OpenSSL CLI on PATH.

```sh
cmake --build build/rel --target test_ssl_pem
python3 scripts/test_ssl_pem.py build/rel/test_ssl_pem
```

The driver generates temporary RSA-2048 and P-256 keys. It exercises the
plugin API in memory, sends an encrypted message and checks the plaintext.
Each rejected input is followed by a successful handshake on the same
server handle. The negative cases cover encrypted, missing, malformed,
oversized and mismatched inputs, plus a FIFO on Unix.

On 17 December 2026, all 17 cases passed on macOS ARM64, macOS x86-64
under Rosetta, the ARM64 iOS 27.3 simulator and
[Linux CI](https://github.com/avwohl/iospharo/actions/runs/50027221079).
The iOS device library built with the JIT disabled. No physical device
was used. On macOS the same cases passed with AddressSanitizer and
UndefinedBehaviorSanitizer on the Apple backend and OpenSSL 3.5 and 4.1.

## Pharo 15 comparison, 17 December 2026

These results use build 257 (`0428306`) on macOS 27.3. Both builds used
the same disposable image on ARM64 and x86-64 under Rosetta. The baseline
was `ed337a41` and the implementation was `e838f948`.

| Check | Baseline | With PEM support |
|---|---|---|
| HTTPS GET | Connection closed | `secure` |
| Missing file, certificate without key, garbage | All three closed | All three closed |
| Two connections | Connection closed | `secure` twice |
| Stop and restart | Connection closed | `secure` twice |
| Re-enabled Teapot HTTPS test | Timed out on both | Passed on both |

The six connection probes also closed on stock ARM64 Cog. The Teapot
fixture uses a public 1024-bit RSA key for this comparison only. The
native tests use newly generated keys, including on Linux.

### Reproduce the focused test

Set `SSL_ZINC` and `SSL_TEAPOT` to local checkouts of
[Zinc](https://github.com/svenvc/zinc/tree/00bdaf30b567f81bf986dde4f77de69be787897c)
and [Teapot](https://github.com/zeroflag/Teapot/tree/e0e125da40bbde6cfddf38d1ebbf938d8f7eb3a5).
The links identify the exact source used for the comparison. Set `COG` to
the absolute path to the stock Pharo executable, `BASE` to the clean image
with its changes and sources alongside it, and `VM` to the absolute path
to the `test_load_image` executable being tested. Leave loopback port 1443
free for Teapot.

```sh
export SSL_ZINC SSL_TEAPOT
export PHARO_WORK="$(mktemp -d)"
export VMRUN_IMAGE="$PHARO_WORK/images/ssl.image"
scripts/vmrun.sh prep "$COG" "$BASE" "$VMRUN_IMAGE" scripts/cogdiff/ssl_pem_setup.st
scripts/vmrun.sh eval "$VM" scripts/cogdiff/ssl_pem_server.st
scripts/vmrun.sh test "$VM" TeapotSslTest testHttpsGet
```

The setup script keeps the image's Zinc and Zodiac classes and adds
`ZnSecureServer` from Zinc. Loading Teapot's full dependency set on this
image left an obsolete `ZnConstants`, so HTTP requests failed before TLS.
The script loads Teapot's core and tests, limits the listener to loopback
and keeps the PEM in the run directory. The upstream test skips a
commented-out GET. The script activates the request and compares the
response body with `secure` because `ZnEasy get:` returns a response object.
This focused result leaves the historical package totals unchanged.
