# libemail-client

The mail client logic of email-cli (IMAP, SMTP, the Gmail REST API) as a C
library, so that other programs of the workspace send and read mail natively
instead of starting `email-cli` (`policies/local-service-access-model.md`,
"The client is the interface"; tickets EMAIL-101, EMAIL-99, EMAIL-100).

## Packages

One build produces three packages:

| Package | Contents |
|---|---|
| `email-cli` | the five programs, fully static (EMAIL-103): no dependency |
| `libemail-client0.8` | `libemail-client.so.0.8` (real file `.so.0.8.X.Y`, the package version); `shlibs` asks for `>=` the version; needs libc and OpenSSL only |
| `libemail-client0.8-dev` | `/usr/include/email-client0.8/email-client.h`; `libemail-client.so` and `.a` in `/usr/lib/<arch>/email-client0.8/`; pkg-config `email-client-0.8`; CMake `find_package(email-client 0.8)`; `libemail-client(3emailclient08)`; depends exactly on the runtime package of the same build, and on `libssl-dev` (the pkg-config file requires `openssl`, the CMake file finds OpenSSL), and on `zlib1g-dev` and `libzstd-dev` (the static link line, `pkg-config --libs --static`, names `-lz -lzstd` because `libcrypto.a` uses them) |

**The series rule** (EMAIL-328, `policies/packaging-and-release-model.md`):
the SONAME and both package names carry the series of `project()` (`0.8`),
major.minor while the major is 0, else the major
(`cmake/client_series.cmake`).  A break in the second number gives a new SONAME
and new package names, installable beside the old ones; a new third or fourth
number changes neither.  Programs depend on the series package with a minimum.
A consumer keeps `#include <email-client.h>`; the include path comes from the
CMake target (`email-client::email-client`, `email-client::email-client_static`)
or from pkg-config.  `email-cli` depends on no package: the programs carry the
library inside.

## Two forms, one set of objects (EMAIL-103)

`libemail-client/CMakeLists.txt` compiles the sources once (an object library)
and links them into `libemail-client.so.0.8` (what other programs link) and
`libemail-client.a` (what the email programs and the unit tests link).  The
library needs OpenSSL and nothing else: the TCP/TLS layer (`net_tls.c`), the
HTTP/1.1 client (`http_client.c`: Content-Length, chunked and close-delimited
bodies, no redirects or proxies) and the SMTP client (`smtp_adapter.c`: smtps
or STARTTLS, AUTH PLAIN or LOGIN, dot stuffing) are its own.  Name resolution
is the C library's `getaddrinfo()`.  Certificates are verified with the host
name checked; the trusted CAs are `SSL_CERT_FILE` when set, otherwise
OpenSSL's defaults plus the bundle paths of Debian, RHEL, openSUSE and Alpine.


## Who uses it

Since EMAIL-99 the programs of this repository (`email-cli`, `email-cli-ro`,
`email-tui`, `email-sync`) reach a mail server only through this library:
`libemail/src/infrastructure/mail_account.h` turns their `Config` into an
`emc_account` and opens the client. They link its static form.

The protocol modules (`imap_client`, `gmail_client`, `gmail_auth`,
`gmail_sync`, `mail_client`, `smtp_adapter`, `compose_service`, `json_util`)
live in `libemail-client/src/` and nowhere else (EMAIL-100); the programs'
build no longer compiles them. The unit tests still exercise those modules
directly, from their new place.

## Interface (`email-client.h`)

All names start with `emc_`; everything else in the object is hidden.

| Function | Does |
|---|---|
| `emc_open(&c, &account)` | copies the account; no network traffic |
| `emc_open_ex(&c, &account, &endpoints)` | the same, with the service endpoints and test switches of `emc_endpoints` (the Gmail API base, the token URL, a test token, a fixed OAuth2 state, no built-in credentials); NULL fields mean Google's. The library reads no environment variable for them (EMAIL-347) |
| `emc_account_load(name, &account, err, len)` / `emc_account_free` | reads the named account of the calling user's email-cli configuration (`~/.config/email-cli/accounts/NAME/config.ini`), credentials decrypted as email-cli does (plaintext and `enc:` alike); prints nothing, rewrites nothing. Failures: `EMC_ERR_NO_ACCOUNT` (no such account), `EMC_ERR_CONFIG` (unreadable, incomplete, or a non-TLS server), `EMC_ERR_CREDENTIAL` (an `enc:` value cannot be decrypted), each with its own text in `err` (EMAIL-231) |
| `emc_connect` | connects now (every other operation connects on demand) |
| `emc_send(c, &message, &result)` | composes, sends, optionally saves a sent copy; returns the outcome and the Message-ID |
| `emc_compose`, `emc_send_wire`, `emc_reply_meta` | the same in steps: build the wire form, send it, read reply data |
| `emc_list_folders` / `emc_list_messages` / `emc_fetch_message` | the short read interface |
| `emc_list_names`, `emc_list_with_ids`, `emc_select`, `emc_select_ext`, `emc_search`, `emc_fetch_headers`, `emc_fetch_body`, `emc_fetch_flags`, `emc_fetch_flags_changedsince` | the full read interface (CONDSTORE/QRESYNC included) |
| `emc_set_flag`, `emc_mark_junk`, `emc_mark_notjunk`, `emc_trash`, `emc_delete`, `emc_move_to_folder`, `emc_modify_label`, `emc_create_label`, `emc_delete_label`, `emc_create_folder`, `emc_delete_folder`, `emc_append` | changes on the server |
| `emc_sync`, `emc_rebuild_indexes` | Gmail synchronisation into the local store |
| `emc_gmail_authorize_with(&account, &auth, &token)` | OAuth2 authorization code with a loopback redirect (not the device flow, which excludes the Gmail scope); the URL goes to the `show_url` callback, the code comes by loopback listener or by the `read_redirect` callback (paste mode); prints nothing, starts no browser, the reason is in `auth.error`. `emc_gmail_authorize` is the old call, kept for the ABI, and only refuses |
| `emc_gmail_authorize_ex(&account, &endpoints, &auth, &token)` | `emc_gmail_authorize_with` with the endpoints of `emc_endpoints` (the token URL, the fixed state, no built-in credentials) |
| `emc_log_open`, `emc_log_close` | the library's own log (the programs point it at their log file) |
| `emc_take_security_notice` | the pending "revocation could not be checked" notice, if any |
| `emc_close`, `emc_free_list`, `emc_strerror`, `emc_last_error`, `emc_version` | housekeeping |

## Rules

- **No audit.** The library returns the outcome and the message id
  (`emc_send_result`); the caller writes its own audit record.
- **No terminal.** The caller passes an `emc_account`, or has
  `emc_account_load()` read a stored one; that is the only read of the user's
  home, and the library never prompts and prints nothing.
- **TLS is mandatory.** `emc_account.insecure_tls` disables certificate
  verification (and the revocation check) and exists for test servers only.
- **Network errors say where and why** (EMAIL-238): a connect, TLS or I/O
  failure names the stage (resolve, connect, handshake, read, write), `host:port`,
  the OpenSSL error string (with the certificate verify reason) or the `errno` text,
  and `timed out after N s` for a timeout, e.g. `Could not connect to 192.0.2.1:993
  (connect failed: Connection refused)`.  `net_connect()` returns it in `err`;
  `net_conn_error()` holds the reason of the last failed read or write.
- **Revocation is checked** (EMAIL-102, network-and-config-model.md): after the
  chain is verified, the leaf certificate is checked, OCSP first at the
  responder it names (plain HTTP, answer verified against the trust store),
  then the CRL it names (downloaded, signature checked, cached on disk with its
  validity; an expired CRL counts as none and the message says it expired).
  A certificate known to be revoked is refused (`X509_V_ERR_CERT_REVOKED`).
  When neither source can be used the connection goes on, an error-level log
  entry is written and `emc_take_security_notice()` returns the text; at most
  one signal per certificate (SHA-256 fingerprint) and 6 hours, recorded in
  `$XDG_CACHE_HOME/email-cli/revocation/signals`.  The check runs for IMAP
  (OpenSSL verify callback), SMTP and the Gmail API (the same callback on the
  library's own TLS contexts), in `tls_revocation.c`.  A certificate that names no responder and
  no CRL gives the same signal.  `SSL_CERT_FILE` names the trusted CA file for
  both stacks (as OpenSSL does).
- **HTTP responses are bounded** (EMAIL-327).  A response body larger than the
  limit of its request (8 MiB for OCSP and CRL, 16 MiB otherwise) is refused,
  whatever its framing; a chunk size that does not fit is refused before its
  data is read.  An OCSP or CRL fetch is also given up after 5 s in all (one
  read in progress may add its own limit of 5 s).
- **A failed copy to the sent folder is not a failed send**: `saved_copy` is 0.
- **Gmail** accounts send through the REST API; `host`/SMTP fields are unused.
- **Signals do not fail an operation.** A signal that interrupts a blocking
  read or write of the IMAP connection (a `SIGCHLD` handler installed without
  `SA_RESTART`, a timer) is retried, not reported as a connection error.
- **IMAP and SMTP failures carry the step and the server's words**
  (EMAIL-237, CLAUDE.md "Error messages instead of a log file").  IMAP
  writes, on stderr, `ERROR: IMAP <step> failed at host:port as user[, folder
  F]: <status line>`; SMTP returns the same shape in the reason of
  `smtp_send` (`SMTP <step> at host:port as user failed: server replied 550 ...`).
  Steps: connect, TLS, greeting, LOGIN/AUTH, the command verb (SELECT, UID FETCH,
  UID STORE, ...), EHLO, STARTTLS, MAIL FROM, RCPT TO, DATA, message.  The
  status line is the server's tagged or numeric reply, bounded and on one
  line; a `* BYE`, a closed connection and a timeout (`imap_set_io_timeout`,
  `smtp_set_io_timeout`) are named as such.  Neither a password nor a message
  body is ever put into a message.
- One handle per thread.

## Tests

`tests/unit/test_email_client.c` drives the interface against in-process mock
servers (TLS SMTP, TLS IMAP, Gmail over HTTP).
`tests/unit/test_tls_revocation.c` generates a small PKI and runs the revocation
check against forked OCSP/CRL servers and TLS servers (good, revoked, down,
expired CRL, cache, 6-hour signal, IMAP and HTTPS paths, host name check). `tests/unit/test_net_clients.c`
drives the HTTP and SMTP clients against forked mocks. `tests/functional/
run_static_binaries.sh` runs the binary alone in an empty root against the mock
servers. `tests/functional/run_package_policy.sh` checks the packaged artefact: dependencies, `shlibs`,
the ldconfig trigger, that only `emc_*` symbols are exported, and that a
program compiles against the installed header and runs.

### Shared state: logger and local store (EMAIL-118)

The library's objects include `core/logger.c`, `core/fs_util.c` and
`infrastructure/local_store.c`, the same sources the programs use.  Their
state is file-static, so the number of copies depends on how a program links:

- **Static programs** (all five of this project): the linker keeps one copy of
  each, so the program and the library share one log stream and one account
  base.  `emc_log_open` after the program's own `logger_init` therefore opens
  the same file twice; `logger_init` treats a second open of the same path as
  a level update (no second banner, no leaked stream) and a different path as a
  switch (the old stream is closed).
- **Dynamic users of `libemail-client.so.0.8`**: the library exports only the
  `emc_*` API (no `logger_*`, no `local_store_*`), so it keeps a private copy.
  Its log is opened with `emc_log_open` and its local store is set by each
  `emc_*` call that needs one (`emc_sync` and `emc_rebuild_indexes` open the
  account's store, select it for the call and select the caller's back,
  EMAIL-347); nothing of it depends on the host program.

Decision: the library is the owner of its own state when used as a shared
library, and shares the program's when linked static; no cross-copy handshake
is needed because the programs never mix the two forms.
