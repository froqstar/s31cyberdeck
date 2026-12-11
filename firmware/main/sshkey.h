/* On-device SSH identity: an ed25519 keypair generated on first use, private
 * key persisted to NVS (never leaves the deck), public key exported as an
 * authorized_keys line. sshmgr authenticates in memory with
 * ssh_userauth_publickey() — no key file, no filesystem. */
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "libssh/libssh.h"

/* Load the device key from NVS; generate + persist it on first use.
 * Idempotent — safe to call repeatedly. */
esp_err_t sshkey_load(void);

/* True once the private key is available. */
bool sshkey_ready(void);

/* The loaded private key, or NULL until sshkey_load() succeeds. */
ssh_key sshkey_privkey(void);

/* Write the authorized_keys line "ssh-ed25519 <b64> deck@<device-name>" into
 * buf (NUL-terminated). Returns bytes written, or 0 on failure / no key. */
int sshkey_authorized_keys_line(char *buf, int buf_len);
