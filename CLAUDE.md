# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Workspace policies

This project follows the workspace policies in `../policies/` (GitHub
`csjpeter/policies`, private). They stand above this project. **Before changing
anything, read the ones that touch your task**; start from
`../policies/README.md`, which lists them all. When this file and a policy
disagree, stop and tell the owner; do not choose silently.

The ones that bind every task:

- `change-flow-model.md` and `issue-tracking-model.md`: every change has a
  ticket in the issue manager and a branch named exactly after its key; commit
  messages carry the key; a finished ticket goes to `READY`, and the owner closes.
- `project-boundaries-model.md`: this project writes only inside its own
  directory. **It never writes into `policies/`**; a finding about a policy or
  another project is filed as a ticket under the key that owns it.
- `testing-model.md`: every behaviour has a test that fails without the change;
  tests keep every path under `build/` and never use `/tmp`.
- `manage-sh-model.md`, `packaging-and-release-model.md`,
  `dependencies-model.md`: build, package and link the way they say.
- `source-header-model.md`, `licensing-model.md`: every source and script
  carries the header; the licence is the project's own.
- `platform-scope-model.md`, `private-names-model.md`: Linux only for now; the
  owner's private domain appears in no file.

Working through the approved tickets of this project by itself is the
`work-on-tickets` skill.

## Build Commands

```bash
./manage.sh build      # Release build → bin/{email-cli,email-cli-ro,email-tui,email-sync,email-import-rules}
./manage.sh debug      # Debug build with Address Sanitizer (ASAN)
./manage.sh test       # Unit tests with ASAN
./manage.sh valgrind   # Unit tests with Valgrind
./manage.sh sanitize   # unit+functional+pty+integration with every program under ASan+UBSan (logs in build/sanitize)
./manage.sh memcheck   # the same suites with every program under Valgrind (logs in build/valgrind)
./manage.sh coverage   # GCOV/LCOV coverage: every suite once, raw counters per kind in
                       # build/coverage/{unit,functional,pty,integration}; no threshold
./manage.sh static     # devboard-cli code-quality against code-quality.allow (a step of check); --full, --gate2
./manage.sh check      # QA 1 (the developer's gate): static, unit, functional, pty, integration, package checks; skips the suites when only non-code paths changed
./manage.sh check-deep # QA 2 (a checker agent, not a ticket): valgrind, sanitize, coverage, code-quality; results in build/result/
./manage.sh clean      # Remove build artifacts
./manage.sh integration # Integration test against a per-agent Dovecot process (no container)
./manage.sh deps       # Install system dependencies (Ubuntu 24.04 / Rocky 9); includes test-base
./manage.sh run        # Release build + launch email-cli
./manage.sh install    # Release build + install binaries into ~/.local/bin
./manage.sh uninstall  # Remove installed binaries from ~/.local/bin
./manage.sh package [deb|rpm|all]  # Build CPack distribution package(s)
./manage.sh clean-logs # Purge application log files
./manage.sh help       # Show available commands
```

The tree has git submodules (`deps/libptytest`, `deps/libtuikit`): clone with
`git clone --recurse-submodules`, or run `git submodule update --init` in an
existing checkout, before building.

There is no Makefile — `manage.sh` calls CMake directly. A single unit suite runs with `./manage.sh test <name-part>`, a functional phase with `./manage.sh functional <phases>`, a PTY suite with `./manage.sh pty <suite> [<name-part>]` (see `docs/dev/testing.md`).

The functional suite has no dedicated `manage.sh` target; run it directly with
`./tests/functional/run_functional.sh` after a build (it drives the mock IMAP /
Gmail servers itself).

## Architecture

The project follows a strict layered CLEAN architecture with zero circular dependencies:

```
Application    →  src/main.c, main_ro.c, main_sync.c, main_tui.c, main_import_rules.c
                  src/cli/   the command tables of email-cli and email-cli-ro
Domain         →  libemail/src/domain/{email_service,email_text,history_service,
                                        sync_lock,cron_table,sync_flags,server_push}.c
Screens        →  libemail/src/domain/{screen_list,screen_list_rows,screen_list_act,screen_reader,
                                        screen_folders,screen_labels,screen_accounts,
                                        screen_outcome,history_view}.c
Infrastructure →  libemail/src/infrastructure/{config_store,local_store,local_store_io,local_queue,setup_wizard,
                                                  mail_rules,when_expr,op_history}.c + mail_account.h
Core           →  libemail/src/core/{logger,fs_util,config,mime_util,html_parser,html_render,
                                     imap_util,input_line,path_complete}.c + raii.h
Platform       →  libemail/src/platform/{terminal,path,process,clock,credential_key}.h + html_medium.h
                    libemail/src/platform/posix/{terminal,path,process,clock,credential_key,html_medium}.c    (Linux)
Mail client    →  libemail-client/src/{email_client,mail_client,imap_client,gmail_client,
                                         gmail_auth,gmail_sync,smtp_adapter,tls_revocation,net_tls,http_client,compose_service,
                                         json_util}.c   (shared library libemail-client)
```

Dependency rule: every layer may depend on layers below it; `platform/` sits
alongside `core/` and is depended upon by `domain/` and `infrastructure/`.
No layer may contain `#ifdef` guards for platform selection — that is the
build system's (CMake's) responsibility.

**Command line (EMAIL-357):** a command of `email-cli` is a row of a table (name, handler,
flags) in `src/cli/`; `cli_app.c` finds it, loads the account and runs it.  The rows that only
read are in `cli_read.c`, the one table `email-cli-ro` links; a new command is a new row, its
help page in `main.c` and, when it writes, its name in `main_ro.c`'s refused list.

**Screens:** `email_service.c` draws no screen (no tuikit include); the interactive views are
the `screen_*.c` modules (`screen_internal.h`), and what a list or account screen ends with is an
enum of `screen_outcome.h`.

**Data flow:** `cli_app.c` initializes logger, paths, and local store → loads config (or runs `setup_wizard` on first run) → calls `email_service` → which uses `libemail-client` (`emc_*`) to talk to the IMAP server or Gmail REST API → results go to stdout, messages stored in `~/.local/share/email-cli/accounts/`, diagnostics to `~/.cache/email-cli/logs/`.

**Mail access (EMAIL-99, EMAIL-100):** the programs reach a mail server only
through **libemail-client** (`libemail-client/`, a shared library with its own
packages, see `docs/spec/libemail-client.md`).  `infrastructure/mail_account.h`
is the bridge from `Config` to the library's account.  The protocol modules
(IMAP, Gmail, SMTP, message composition) live in the library's directory only;
`libemail` holds the programs' own parts (configuration, local store, rules,
domain service, screens).

**Link form (EMAIL-103, EMAIL-352):** the five programs carry every library of the
workspace and of third parties inside (libemail-client's static form, OpenSSL, libtuikit; one
binary, no package but libc6), and link **only the C library dynamically**: glibc's NSS and
dlopen parts (`getaddrinfo`, `getpwuid`, `iconv`) need the glibc of the run time, so the binary runs
on any system with at least the glibc of the build; the release is built on the oldest supported
system (`docs/portability.md`).  `ldd` lists the C library and the loader only
(`tests/functional/run_static_binaries.sh`).  The library is built in both forms from the same
objects: `libemail-client.so.0.8` (the series, `cmake/client_series.cmake`) for other programs and
`libemail-client.a` in `-dev`.  A CA bundle is found at the usual distribution paths or named by
`SSL_CERT_FILE`; the common single-byte character sets are built in (`core/charset.c`).

**Gmail support:** Gmail accounts use the native Gmail REST API (OAuth2, over the library's own HTTP client), not IMAP. The setup wizard offers account type selection ([1] IMAP / [2] Gmail). Gmail uses label-based navigation instead of folders. See `docs/spec/gmail-api.md` for the full specification.

**Config** is stored at `~/.config/email-cli/config.ini` with mode 0600 (IMAP host, user, password, folder). Gmail accounts add `GMAIL_MODE=1`, `GMAIL_REFRESH_TOKEN`, and optional `GMAIL_CLIENT_ID`/`GMAIL_CLIENT_SECRET` fields.

**Operation history (EMAIL-226):** every state-changing operation is recorded in the
append-only `<data dir>/email-cli/history.tsv` (`op_history.c`; the mail operations by
`history_note_*` in `history_service.c`, the rule, account and setting steps by their
stores) and taken back with `history_revert()`; secrets are recorded as `changed`.
CLI: `history`, `revert <id>`, `-q`; TUI: `H` (`history_view.c`, libtuikit `tui_histview`).
See `docs/spec/operation-history.md`.

**Local store** uses account-based directories with reverse digit bucketing and text indexes. See `docs/spec/local-store.md` for the full specification.

## RAII Memory Safety

The project uses GNU `__attribute__((cleanup(...)))` for automatic resource deallocation — see `libemail/src/core/raii.h`. Macros like `RAII_STRING`, `RAII_FILE`, `RAII_DIR` eliminate manual `free()`/cleanup boilerplate. New resources should use these macros rather than manual cleanup.

## Custom Test Framework

No external test libraries are used. Tests use `ASSERT(condition, message)` and `RUN_TEST(test_func)` macros from `tests/common/test_helpers.h`. Unit tests live in `tests/unit/`, functional tests in `tests/functional/` (with a mock IMAP state machine server).

## Language & Standard

C11 (`-std=c11`). Linked against libssl (OpenSSL) only: IMAP, SMTP and the Gmail REST API all run on libemail-client's own TLS, HTTP and SMTP code (no libcurl, EMAIL-103). All public functions should have Doxygen-style comments.

## GNU/Linux CLI Conventions

New commands and options must follow standard GNU/Linux CLI conventions:

- **`--help`** must be supported for every command and for the bare binary.
  `email-cli --help` shows the general help page.
  `email-cli <cmd> --help` shows the same page as `email-cli help <cmd>`.
- **`--version`** should be added when a version string is available.
- Long options use `--option-name` (double dash, lowercase, hyphen-separated).
- Short single-character aliases (`-h`, `-v`) are welcome but not required.
- Exit codes: `0` = success, non-zero = failure (use `EXIT_SUCCESS`/`EXIT_FAILURE`).
- Errors go to **stderr**; normal output to **stdout**.

## Error messages instead of a log file (owner, 2026-10-27)

**Goal: a production fault can be understood and traced from its error message alone, without a log file.** A client should not need a log (`../policies/logging-model.md`); the session log of `logger.h` is tolerated, off unless asked for, and not extended. An error shown to the user must therefore carry what a log line would have:

- **what failed** (the operation, in the user's terms) and **where** (account, folder or message id, server and port, the protocol step: connect, TLS, login, SELECT, FETCH, send, REST call);
- **what the other side said**, verbatim and bounded: the IMAP/SMTP status line and code, the Gmail REST HTTP status, `error.status`, `error.message` and `reason`, the OpenSSL error string, `errno` text;
- **what to try** when the cause is known (re-run `login`, check the clock, the quota, the scope).

This matters most for faults the tests cannot produce without the real server (Gmail, a particular IMAP server): the mock servers in `tests/functional/` must be extended to answer with such a refusal, and each error path has a test that checks the message holds the server's words. Secrets (passwords, tokens, message bodies) never go into an error message.

## Dependency Policy

**Keep external dependencies minimal.**  The project intentionally uses only the C standard library, POSIX, and libssl (OpenSSL).  Before reaching for a new library, exhaust stdlib/POSIX options first.  New runtime dependencies require explicit justification and user approval.

The one library of the workspace used at run time is **libtuikit**
(`deps/libtuikit`, a git submodule pinned to a release tag, now v0.3.6.307, the
series 0.3; the system way uses `libtuikit0.3-dev`), linked
**statically**: the binaries carry no run-time dependency on it, and the
package declares none.  It replaces this project's own terminal code module by
module (EMAIL-28).  Migrated: terminal size, raw mode, key decoding and
character width (`platform/posix/terminal.c` is an adapter over `tui_tty_*` and
`tui_cp_width`), the masked password prompt on a terminal
(`tui_tty_read_password_masked`) and the line editor (`core/input_line.c` is the editing
of `tui_lineedit_handle` in a loop of its own that also redraws on a resize,
EMAIL-109) and, since EMAIL-79, the row lists: accounts,
folder tree and flat view, message list, Gmail label browser, rules editor,
attachment picker and the rule condition list are `tui_table` views drawn
through `libemail/src/core/tui_frame.c`.  Since EMAIL-110 the help overlay
(`tui_dialog_help`), the label picker (`tui_dialog_checklist`) and the address
and file drop-downs (`tui_table` rows) are libtuikit widgets too, drawn as
overlays by `tui_frame_overlay()` / `tui_frame_run_dialog()` so that the view
stays visible around them.  Not migrated: the reader and the compose screens,
which stay printf-based; until a module is migrated, the old code stays
authoritative.
`deps/libptytest` is the PTY test harness, test-only.

## Platform

Outside `platform/posix` the time is read only through `platform/clock.h`; the
mail service starts processes only
through the port of `platform/process.h` (EMAIL-340); a test gives fake
processes.  A rule about time asks `clock_check()`; a test sets the values it
compares, never the clock (EMAIL-371).
Its `run()` waits by silence: an idle limit (ten minutes), a ceiling (an
hour) and a grace after the program exited, `PlatformRunLimits` (EMAIL-343).

**The target platform is Linux (Debian).** A release for, or support of, macOS,
iOS, Android or Windows is not a goal and nothing in this project may claim it
(see `../policies/platform-scope-model.md`).  What binds the project to Linux is
listed in `docs/portability.md`; keep that file current when a new Linux-specific
dependency is added.

Platform-specific behaviour is isolated in `libemail/src/platform/`: a thin C
header per concern (`terminal.h`, `path.h`, `process.h`, `credential_key.h`,
`html_medium.h`, `clock.h`) and its implementation in `platform/posix/`, chosen by CMake.
No `#ifdef` platform guards in shared code, and none written for a platform
nobody builds on.  Prefer standard C11 / POSIX where the portable form is no
harder to write; GCC is the compiler.

## Documentation

```
docs/
  README.md               ← index
  spec/                   ← behavioural specification (commands, local-store, etc.)
  dev/                    ← developer guides (testing, logging)
  adr/                    ← Architecture Decision Records (CLEAN arch, RAII, test framework)
  userstories/            ← numbered user stories (US-1 …), one file each
deps/
  libtuikit/              ← terminal toolkit (git submodule, linked statically)
  libptytest/             ← PTY-based terminal test library (git submodule, pinned to a release tag)
```

## Claude Code Usage Guidelines

- Use direct Grep/Read/Edit tools for targeted changes. Use Agent for genuinely parallel, independent work.
- Avoid reading entire large files when only a section is needed — use offset/limit.
- Prefer direct edits over exploratory agents when the change location is known.
- Do **not** keep a persistent project-memory store (e.g. `.claude/memory/`).
  The authoritative project state lives in the repository itself: `docs/spec/`
  for behaviour, `docs/adr/` for decisions, the issue manager (`issue-cli`, project `EMAIL`) for
  open work and defects, and the git history for what has been done.
