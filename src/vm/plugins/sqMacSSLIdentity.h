#pragma once

#include <Security/Security.h>

/* Create a retained identity from a combined PEM file without a keychain. */
SecIdentityRef sqCopyPEMIdentity(const char *path);
