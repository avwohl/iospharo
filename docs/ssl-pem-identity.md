# SqueakSSL: server certificate from a PEM file

## What the plugin does

Zodiac says that the certificate name of a server session is the full path of
a .pem file (`ZdcPluginSSLSession>>certificateName:`).  `ZnSecureServer`
passes that path to the plugin.

When the certificate name starts with `/`, the macOS plugin
(`src/vm/plugins/sqMacSSL.c`) does these steps:

1. It reads the file (a regular file, 256 KB at most).
2. It takes the first CERTIFICATE block and the first private key block.
   The key block is `RSA PRIVATE KEY` (PKCS#1), `PRIVATE KEY` (PKCS#8) or
   `EC PRIVATE KEY`.  The plugin refuses an `ENCRYPTED PRIVATE KEY` block.
3. It builds a PKCS#12 blob in memory with CommonCrypto.
4. It imports the blob with `SecPKCS12Import` and the option
   `kSecImportToMemoryOnly` (public API, macOS 15 and iOS 18).
5. It gives the identity to `SSLSetCertificate`.

The identity stays in process memory.  The code does not create, open, search
or change a keychain.  The code does not use a private API.  A file that is
missing, unreadable or wrong gives a failed setup, and the accept answers
`SQSSL_GENERIC_ERROR`.  With a log level above 0 a line goes to stderr.

When the system is older than macOS 15 or iOS 18, the setup fails with a log
line.  There is no fall back to a keychain.

A certificate name that does not start with `/` keeps the old behavior: a
keychain query by subject.

## What `SecPKCS12Import` accepts (measured, macOS 27, 2026-11-17)

With `kSecImportToMemoryOnly`, and a blob made by the plugin code:

- No MAC: status -26275 (errSecDecode).  The blob needs a MAC.
- Unencrypted `keyBag` with a MAC: status 0, one item, but no identity.
- `pkcs8ShroudedKeyBag` with 3DES (pbeWithSHAAnd3-KeyTripleDES-CBC) and a
  MAC: identity.
- `pkcs8ShroudedKeyBag` with PBES2 (PBKDF2-HMAC-SHA256, AES-256-CBC) and a
  MAC: identity.  The plugin uses this form.
- A blob from OpenSSL 4 (default) and from `-legacy` with password `x`:
  identity.  A blob from `-legacy` with an empty password: -25293.  The
  plugin uses a fixed non-empty password.

The password protects only a blob that never leaves the process.

## Not covered

- A chain with more than one certificate: the plugin uses only the first certificate.
- An encrypted private key.
- macOS older than 15.
- Linux (`sqGenericSSL.c`): the file loads with `SSL_use_certificate_chain_file`
  and `SSL_use_PrivateKey_file` on the SSL object.  Only CI compiles this code.
  OpenSSL with the default security level refuses the 1024-bit key of the
  Teapot test ("ee key too small").

## Tests

- `scripts/cogdiff/ssl_pem_server.st`: six checks, our VM against stock Cog.
- Package row 89 (zeroflag/Teapot), `TeapotSslTest>>testHttpsGet`, with the
  entry `/tmp/pharo-work/ssl89/zeroflag-teapot.st` that removes the `self skip`.

The patch for stock Cog is a file for the owner to review.  Do not push the
patch to a pharo-project repository.
