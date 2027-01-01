# Developer Guide: Testing

## Running Tests

```bash
./manage.sh test        # Unit tests with AddressSanitizer
./manage.sh valgrind    # Unit tests with Valgrind
./manage.sh sanitize    # Every program and test with ASan + UBSan; unit, functional, pty, integration
./manage.sh memcheck # The same suites with every program under Valgrind
./manage.sh coverage    # Unit scope and external scope (functional + pty + integration)
./manage.sh integration # Against a per-agent Dovecot process (no container)
./manage.sh static      # the static checks: code quality, headers, names, declared
./manage.sh check       # QA 1: test, functional, pty, integration
./manage.sh check-deep  # QA 2: valgrind, sanitize, coverage, code-quality; results in build/result/
```

`check` is QA 1 (the tests; it runs no static check, `static` does, and the devboard's merge gate runs `static` first); it never runs valgrind, a sanitizer
or the coverage measurement.  When every path changed against the mainline
matches `NON_CODE_PATHS` (top of `manage.sh`: `*.md`, `docs/*`, `man/*`,
`LICENSE*`, `.gitignore`), it runs no suite and
prints `no code changed: suites skipped: LIST`; any other path, a test file
included, runs all of QA 1.  `check-deep` is QA 2, run by a checker agent when
the queue is empty (policies/testing-model.md, "QA levels").

### Running one test

The verbs `test`, `functional`, `pty` and `integration` take any number of
names; a name is exact or a shell pattern, `--list` prints them, and a name that
matches nothing exits 2.

```bash
./manage.sh test test_mime_util         # one unit suite (each runs in its own process)
./manage.sh test 'test_local_*'         # a pattern
./manage.sh functional run_queue        # one functional script
./manage.sh functional 60-62            # functional phases (ranges and lists)
./manage.sh pty compose                 # one PTY suite
./manage.sh pty 'views:test_help_*'     # SUITE:TEST
DEVBOARD_ONLY=test_help_list ./manage.sh pty views
./manage.sh test test_logger:test_x     # SUITE:TEST of a unit suite
./manage.sh functional run_functional:7 # SUITE:TEST of the functional runner: a phase
```

Each test prints `[PASS] name` or `[FAIL] name` (`tests/common/run_test.h`).
A queue item ends after `QUEUE_ITEM_TIMEOUT_S` seconds (1800), a C test after
300 s (a timer of its own, so the test's `alarm()` does not replace it).
The other functional scripts have no single tests.  `JOBS` (default `nproc`) is the number of builders and queue workers.
`check` lists the failed tests of all gates in its summary.

A functional selection pulls in the phases it needs (`PHASE_NEEDS` in the
script: phase 29 uses helpers defined by 26-28, and so on).  A filter that
matches nothing fails the run.

### Where tests keep their files, and which ports they use

No test uses `/tmp` and no test has a fixed port.

- Every fixture is under `build/tests/<category>/work-<pid>/`, removed when the
  process ends (the unit and PTY suites through `tests/common/test_scratch.h`,
  the functional and integration scripts through their exit trap).  A killed run
  leaves its directory under `build/`, and `./manage.sh clean` takes it.
- **Nothing a test starts outlives it** (EMAIL-339).  A test stops its mocks
  itself.  For the run that cannot (an early return, a crash, a SIGKILL), every
  mock server and every child a C test program forks is killed when its starter
  dies (`PR_SET_PDEATHSIG`: `mock_die_with_parent()` in `mock_port.h`, a fork
  handler in `test_scratch.c`).  At the end a leftover fails the run: a C test
  program that exits with a running child (`test_children_left()`), a shell
  runner with a mock of its own (`no_mocks_left` in `wait.sh`).
- Every mock binds a loopback port the kernel picks (`MOCK_*_PORT` unset or 0)
  and writes the port it got to the file named by `MOCK_*_PORT_FILE`; the unit
  tests bind port 0 before they fork; the integration Dovecot listens on a
  kernel-picked loopback port.
- Every suite sets `HOME` to a fixture and unsets the three `XDG_*` variables.

### Waiting: on a condition, never on a duration (EMAIL-324)

No test waits for a clock or for a quiet machine
(`policies/test-strategies-model.md`).  A test waits for the thing it needs (a
port that listens, a file that exists, a child that exited, a process that
blocks for input), polls it often and stops the moment it holds.  **A wait has
no number at the call**: each test has one generous hang limit (300 s, not
scaled by load or by tool), and a wait that reaches it names the event (and
dumps the screen in a PTY suite) and ends the program.
There is one helper per language:

| language | helper | conditions |
|---|---|---|
| C | `test_wait_until(cond, arg)` in `tests/common/test_scratch.c` (polls every `TEST_POLL_MS`, 10 ms) | `test_wait_child`, `test_wait_port`, `test_wait_file`, `test_wait_sleeping` (a process blocks in `read`/`poll`), `test_log_wait`, `test_key_log_wait`, `test_spawn_mock` |
| PTY | `tests/common/pty_hang.h` | `pty_wait_for(s, text)`, `pty_wait_until(s, pred, ctx)`, `pty_wait_exit(s)`, `ASSERT_WAIT_FOR`, `ASSERT_EXIT_STATUS` |
| shell | `wait_for CMD...` in `tests/common/wait.sh` (polls every 0.05 s, hang limit `WAIT_HANG_S`) | `port_listens`, `port_closed` (by `ss`, so a mock that counts connections sees none); `wait_listen`/`wait_closed` of `run_functional.sh` are built on it |

A test of a limit of a program uses a peer or child that never answers or ends
by itself, sets that one limit, and asserts the reason the program gives, not
the elapsed time.  A fake that is to answer late holds its answer until the
test releases it.  A rule about time goes through one check, `clock_check()`
(`platform/clock.h`), and a test sets the values, not the clock.  A claim about
performance counts work (e.g. `append_steps` of the HTML tree).

A mock forked by a unit test binds and listens **before** the fork, so the
client can connect at once: no sleep after the fork.  Absence is shown by a
later positive signal (a mock still answers), never by waiting a while.  A
sleep that must stay is a *stand*, not a wait (a mock that is slow or silent
on purpose, the work time of a queue test item, a watchdog ceiling), and its comment says so.
The integration scripts poll a container (`lxc-attach`) or a sudo-started
server at 0.1 to 2 s, the cost of one check there.  `run_functional.sh` reads
from `/dev/null`: no call of the suite waits for the input of whoever runs it.

A PTY test waits with `PTY_AWAIT(s, condition)` (`tests/common/pty_await.h`)
for the screen the assertions after it expect.  Where the condition may hold
before the action (a key that changes nothing), `PTY_AWAIT_REDRAW` waits for
the program's next output first.  With `PTY_AWAIT_TRACE=1` the waits that were
over before they began, ran out or saw no output are named.

#### The key log: progress the program shows (EMAIL-338)

With `$EMAIL_TUI_KEY_LOG` naming a file, every input loop of the programs
appends `idle SEQ` each time it is about to wait for input with none waiting
and no resize pending (`terminal_idle_mark()`, `libemail/src/platform/terminal.h`).
It is a hook of the shipped binaries for tests and scripts, like
`$EMAIL_TUI_NOTICE_LOG`; without the variable it does nothing.  The program
checks and writes under `flock()` on the file, and the test gives its input
holding that lock and notes the size of the file: a longer file means the input
is handled and drawn, so no test needs a settle time (EMAIL-344, EMAIL-371):

- PTY suites include `tests/common/pty_keys.h`, which gives every session its
  own log, wraps `pty_run`, `pty_send*`, `pty_resize` and `pty_signal` and
  offers `pty_keys_done(s)`.  The masked password prompt reads inside the
  library and writes no record: wait for what it draws.
- Unit tests that type through `tests/unit/pty_stdio.h` mark a step boundary
  with `|` in the key string: what follows is typed once the unit waits again.
  So an Esc is never taken for the start of an Alt+key.

The waits left are listed in `tests/wait-allow.txt`, per file and function, each
line with its reason; `run_wait_audit.sh` counts sleeps, settle times,
`poll`/`select` calls and the `|` marks, and refuses a new one and a line without
a real reason.

## The code quality check (EMAIL-342)

The code measures (function length, parameters, nesting, branches, file size,
unused functions, writable globals, headers that compile alone, forbidden symbols
of the logic modules) are held by the devboard's tool, `devboard-cli
code-quality` (`../policies/code-design-model.md`); the project has no script of
its own.  The machine that runs it needs the `devboard` package.

| File | Holds |
|---|---|
| `code-quality.conf` | source and test directories, compiler options, logic modules |
| `code-quality.allow` | the sites past a measure, made by the tool; it can only shrink |

| Step | Runs | Fails on |
|---|---|---|
| `./manage.sh static` (before `check`) | headers, names, declared and the ratchet | a new, grown or stale site; a line the mainline's allow file lacks |
| `./manage.sh static --gate2` (in `check-deep`) | the full analysis | more listed sites than at the last green gate 2 |
| `./manage.sh static --full` | the report by payoff | nothing (no verdict) |

The last green gate 2 is the commit in `MANAGE_QA2_SINCE`, else the one a green
run kept in `build/code-quality-gate2.commit`.  A finding leaves only by fixing
the code: repair the site and remove (or lower) its line.  No line is added.

## Unit Tests (`tests/unit/`)

Each source module has a corresponding test file:

| Test file | Module under test |
|-----------|-------------------|
| `test_fs_util.c` | `libemail/src/core/fs_util.c` |
| `test_logger.c` | `libemail/src/core/logger.c` |
| `test_config.c` | `libemail/src/infrastructure/config_store.c` |
| `test_wizard.c` | `libemail/src/infrastructure/setup_wizard.c` |
| `test_local_store.c` | `libemail/src/infrastructure/local_store.c` |
| `test_imap_client.c` | `libemail-client/src/imap_client.c` |
| `test_email_client.c` | `libemail-client/src/email_client.c` (the public `emc_*` interface) |
| `test_mime.c` | `libemail/src/core/mime_util.c` |
| `test_imap_util.c` | `libemail/src/core/imap_util.c` |
| `test_email_service.c`, `_commands.c`, `_screens.c`, `_pagers.c`, `_rules.c`, `_ports.c`, `_ui.c`, `_net.c` | the mail service and its screens (`libemail/src/domain/email_service.c`, `email_text.c`, `screen_*.c`); `es_test.h` is what they share, `fake_process_port.c` the fake processes (EMAIL-357) |
| `test_screen_outcome.c` | `screen_outcome.c`: the outcome of every key of the list and account screens |
| `test_html_parser.c` | `libemail/src/core/html_parser.c` |
| `test_html_render.c`, `test_html_render_balance.c` | `libemail/src/core/html_render.c` |
| `test_input_line.c` | `libemail/src/core/input_line.c` |
| `test_path_complete.c` | `libemail/src/core/path_complete.c` |
| `test_platform.c` | `libemail/src/platform/` |
| `test_sync_ports.c` | the sync lock verdict, the crontab text edits, the time check and the process port (EMAIL-340); the limits of `run()`: a silent program killed after its idle limit, a chatty one at its ceiling, a finished one not waited for past its grace (EMAIL-343).  Tests of the mail service pass a fake `PlatformProcessPort` to the call under test (`EmailListOpts.proc`, the `proc` argument of the cron calls; EMAIL-347: no setter) instead of real processes |
| `test_local_queue.c` | the queues of `local_queue.c` and the manifest on a full disk: the file is a link to `/dev/full`, every write gives -1 with the cause, and a rewrite keeps the old content (EMAIL-343) |
| `test_server_push.c` | `server_push.c` and `sync_flags.c`: what stays queued after a push, the flags a refused query leaves to the cache, the noted refusal and the Gmail queue of a failed background push (EMAIL-343) |
| `test_main_cli.c` | `src/main.c`: its `main()`, renamed to `email_cli_main` for the runner, runs in a forked child with a scratch `HOME` (EMAIL-332) |
| `test_main_tools.c` | `src/main_ro.c`, `src/main_sync.c`, `src/main_import_rules.c`: their `main()` (renamed `email_ro_main`, `email_sync_main`, `email_import_rules_main`) in a forked child with a scratch `HOME`; `email-sync cron` runs against a fake `crontab` first in `PATH` (EMAIL-333) |
| `test_main_tui.c` | `src/main_tui.c` and `src/rules_tui.c`: email-tui's `main()` (renamed `email_tui_main`) and `rules_tui_editor()` in a forked child on a pseudo-terminal (`pty_stdio.h`) of 24x100 that types the keys of the test (`\|` ends a step, see the key log above); stdout and stderr both go to the terminal and the test reads what was drawn (`plain()`) or the cell colours of the screen through libptytest's emulator.  The mock IMAP and SMTP servers (`tests/pty/mock-*-server`, built for the runner) serve the list, the folder browser and the sends; a key a program reads with `fgets` or a masked password needs `\n` or a step mark before it (EMAIL-334) |

### Writing a New Test

1. Add a `void test_foo(void)` function in the appropriate `test_*.c` file.
2. Use `ASSERT(condition, "message")` for each assertion.
3. Register it with `RUN_TEST(test_foo)` in `test_runner.c`.

```c
void test_foo(void) {
    int result = foo(42);
    ASSERT(result == 0, "foo(42) should return 0");
}
```

### Struct Initialization

Always initialize stack-allocated structs with `= {0}` to avoid Valgrind
uninitialized-value warnings:

```c
Config cfg = {0};   // correct
Config cfg;         // wrong — cfg.ssl_no_verify is garbage
```

### Stdin-dependent Tests

`setup_wizard_run()` reads from stdin. To test it, redirect stdin via a pipe:

```c
int pipefd[2];
pipe(pipefd);
ssize_t n = write(pipefd[1], input, strlen(input));
ASSERT(n > 0, "write to pipe should succeed");
close(pipefd[1]);
int saved = dup(STDIN_FILENO);
dup2(pipefd[0], STDIN_FILENO);
close(pipefd[0]);
Config *cfg = setup_wizard_run();
dup2(saved, STDIN_FILENO);
close(saved);
```

### Build-dependent behaviour, and the hooks that neutralise it

`gmail_credentials.cmake` compiles a `GMAIL_DEFAULT_CLIENT_ID` and
`GMAIL_DEFAULT_CLIENT_SECRET` into the binaries.  Whether they are present is a
property of the build, so any test about "no credentials configured" would
otherwise test a different code path depending on the checkout.  That is how
`test_device_flow_no_credentials` came to walk into the real authorization
flow, open the loopback listener and sit out its own 300-second accept timeout
— while still returning `-1`, so it passed for the wrong reason.

The endpoints and test switches are therefore fields of the account, not
environment reads in the library (EMAIL-347): `Config` inside the library,
`emc_endpoints` at its interface (`emc_open_ex()`, `emc_gmail_authorize_ex()`):

| `Config` field (`emc_endpoints`) | Environment variable of the programs | Effect |
|---|---|---|
| `gmail_no_builtin_credentials` | `GMAIL_TEST_NO_CLIENT_ID` | `get_client_id()`/`get_client_secret()` behave as in a build with no compiled-in credentials |
| `gmail_test_token` | `GMAIL_TEST_TOKEN` | `gmail_auth_refresh()` returns this value instead of contacting Google |
| `gmail_token_url` | `GMAIL_TEST_TOKEN_URL` | the token endpoint, so a local mock server can answer |
| `gmail_oauth_state` | `GMAIL_TEST_OAUTH_STATE` | a fixed OAuth2 state instead of a random one |
| `gmail_api_base` | `GMAIL_API_BASE_URL` | the Gmail REST base URL (the mock server) |

The library reads no environment.  The programs read the variables in one
place, `platform/posix/endpoints.c`, and `mail_account.h` hands them to the
library, a field the `Config` sets winning.  A unit test sets the field of the
account it builds; only a test that drives a whole program (`test_main_cli.c`,
`test_main_tui_mail.h`) sets the variable, and takes it back before its
verdict, because a failed `ASSERT` returns.

A test of a branch that gives up on a network peer asserts the reason the
program names (the limit that ran out), not only the failure: a right value
that comes from another limit is not the same answer.

## Security regression tests (`tests/security/`)

The proof of concept of a security finding becomes a test there
(`policies/security-testing-model.md`) that fails before the fix and passes
after.  The unit runner (ASan in `./manage.sh test`) compiles them as suites:
`tests/security/test_gmail_request_bounds.c` (EMAIL-346: long and quoted label
ids in the Gmail modify and create bodies, the bounded error text) runs as
`./manage.sh test test_security_gmail_request_bounds`.

## Attack surface and fuzz targets (EMAIL-350)

`tests/security/surface.conf` declares the attack surface (`man 5 surface.conf`):
the programs open no listener, so it holds `fuzz-seconds` alone.  Every parser
of outside input has a fuzz target in `tests/fuzz/`: `fuzz_json` (Gmail JSON),
`fuzz_html`, `fuzz_mime` (received messages), `fuzz_when` (rule conditions).
`tests/fuzz/build OUTDIR` builds them with `$CC`; seeds live in
`tests/fuzz/seeds/<target>/`, a crash input found by a sweep is stored in
`tests/fuzz/crashes/<target>/`.  The functional test `run_fuzz_replay` builds
the targets under ASan+UBSan and replays both directories in gate 1.

## The mail service against in-process mocks (EMAIL-335)

`tests/unit/test_email_service_net.c` drives the mail service the way a user does,
inside the unit runner (`HOME` and the store under the scratch directory, no outside server):

- **A TLS IMAP mock** (a forked child, one process per connection, six messages: a long text, one
  with an attachment, one HTML; answers LOGIN, LIST, SELECT with UIDVALIDITY and HIGHESTMODSEQ,
  SEARCH, FETCH incl. CHANGEDSINCE, STORE, COPY, MOVE, EXPUNGE, APPEND, CREATE, DELETE).  Its
  modes make it refuse every change (`NM_REFUSE_WRITE`), show empty folders (`NM_EMPTY`) or no
  folder (`NM_NO_FOLDERS`).
- **A Gmail REST mock** (plain HTTP on loopback, found through `GMAIL_API_BASE_URL`).
- **The pseudo-terminal** of `pty_stdio.h` for the message list, the reader, the folder and
  label browsers and the label picker.  A session that starts against a mock is typed a leading
  step mark (`net_lead`): the program waits on the mock while it starts, which the typist takes for
  waiting on a key, and what is typed before raw mode is set is thrown away.
- The bulk actions of the list, the label change, the folder statuses and the body search are
  called directly, because the test file sees the statics.

Each online scenario has an offline twin (the server is gone, or never was) so that the queueing
paths are tested too.

## How a test is declared, built and found (EMAIL-19)

Every test is one `project_test(<category> <name> ...)` line in
`tests/CMakeLists.txt` (`unit`, `functional`, `pty`, `integration`) and is built
into `build/tests/<category>/bin/<name>`: a compiled binary, or for a script a
symlink to it (scripts resolve their own location with `readlink -f`).  Helpers
that are not tests (the mock servers, the input-line harness) stay in
`build/tests/<category>/`, outside `bin/`.

```bash
cmake --build build --target tests          # every declared test
cmake --build build --target tests-pty      # one category
./manage.sh declared                        # build them and run the gate
```

`./manage.sh declared [TESTS_CMAKELISTS [BUILD_TESTS_DIR]]` is the third gate of
`./manage.sh check`: it fails, naming the test, when a declared test has no
executable in its `bin/` or an executable there is not declared.
`./tests/functional/run_declared.sh` tests the gate against a scratch tree under
`build/`.

## Functional Tests (`tests/functional/`)

`run_functional.sh` calls a program through `cli_run HOME PROGRAM ARGS` (status
0 wanted), `cli_fail` (a refusal wanted) or `cli_here` (the caller's
environment); an unexpected status fails the suite and prints the end of the
output.  Every call of a program runs under `idle_run.c`, whose limits are
hang limits: 300 s without output or 3600 s in all
(`IDLE_RUN_IDLE_S`/`IDLE_RUN_CEILING_S` for one call).

The mock IMAP server (`mock_imap_server.c`) listens on a loopback TCP port the
kernel picks (see `MOCK_IMAP_PORT_FILE`) and implements a minimal IMAP state
machine:

- Accepts multiple sequential connections (SEARCH uses one connection,
  each FETCH uses a separate connection).
- Always authenticates any credentials.
- Returns `* SEARCH 1` (one message exists).
- Returns a hardcoded test email body on FETCH.

`./tests/functional/run_package_dir.sh` is a separate script (it performs its own
release build, so it is not part of the coverage run): it checks that
`./manage.sh package deb` leaves exactly one run's packages in `build/packages/`
and an empty directory with a non-zero exit when packaging fails (a stub
`cpack` first on `PATH` provides the failure).

`./manage.sh headers [DIR]` is the source-header gate (EMAIL-29), the first gate
of `./manage.sh check`: it fails, naming the file, on any `.c`, `.h`, `.sh`,
`.cmake` or `CMakeLists.txt` without the licence, copyright, `Created:` date and
purpose lines. `./tests/functional/run_source_header.sh` tests the gate itself
against a scratch tree under `build/`.

`./manage.sh names [DIR]` is the private-names gate (EMAIL-40): it fails, naming
the file, when a tracked file contains the owner's private domain; the pattern is
built from parts so the script passes its own check.
`./tests/functional/run_private_names.sh` tests the gate in a scratch repository
under `build/`.

`./manage.sh timing [KEY-N]` and the timing log (EMAIL-76): every verb that does
work (`build`, `debug`, `test`, `coverage`, `valgrind`, `functional`, `pty`,
`integration`, `headers`, `names`, `check`, `check-deep`, `package`,
`install`) appends `<UTC time> <verb> <s>s <ok|fail> <commit>` to `build/timing.log`
(`<commit>` is the short HEAD id, `+` after it when the tree was dirty),
success or failure. `timing [KEY-N]` prints `Gate 1 (PROJECT, KEY-N): <total>s (check .., package ..,
install ..)` (`PROJECT` = the directory name; `, KEY-N` left out with no key) from the latest run of each, leaves out a part that never ran, and
prints `Gate 1 (PROJECT[, KEY-N]): not measured` with a non-zero status when there is none; with a
key it comments the line on the ticket, once per measured record: the log
lines used are kept per key in `build/timing.posted`, the same record posts
nothing (exit 0), a record from a newer run posts again even if the text is
identical (EMAIL-121). `./tests/functional/run_timing.sh`
tests the log and the line against a log under `build/`.

`./tests/functional/run_version.sh` (EMAIL-229) tests the package version derivation (`cmake/derive_version.cmake`: `<project version>.<commit count>`, a tag restarts nothing, no git gives the bare version) and `./manage.sh tag-build VERSION`, which tags HEAD `vVERSION` (annotated, local, never pushed; `package` tags nothing, EMAIL-241) in a throwaway repository under `build/`.

`./manage.sh functional` (no phase argument, so also in `check`) runs `run_functional` and then every other declared functional script in `build/tests/functional/bin/`, naming each in a summary; `./manage.sh functional <phase>` runs just that phase. `./tests/functional/run_skill_sync.sh` (EMAIL-125) reads the commands and options from the `--help` pages of `email-cli` and `email-cli-ro` and fails when one is missing from `claude/skills/email-cli/SKILL.md` or when the skill names one the CLI does not have (policies/cli-skill-model.md): a change to a command changes the skill and the man page in the same commit.

`./tests/functional/run_coverage_map.sh` (EMAIL-124) keeps `docs/functional-coverage.md` honest: every command, sub-command and option the programs name in their own `--help` has a row, every row names functional or PTY tests that exist (or a reasoned gap), and a row matching nothing is stale. `./tests/functional/run_parity.sh` (EMAIL-123) does the same for `docs/interface-parity.md`. A change that adds or removes a capability changes its row in the same commit.

`./tests/functional/run_static_binaries.sh` checks that `ldd` lists only the C library and the loader and runs the binary with the C library alone in an empty root (user namespace, `chroot`) against the mock servers with certificate verification on (EMAIL-103).

`./tests/functional/run_term.sh` checks that the programs honour `TERM`: `email-tui` refuses an unset or `dumb` terminal, `email-sync` writes no escape byte there and the erase-line code under `xterm-256color` (EMAIL-108).

`./tests/functional/run_package_policy.sh` checks the package itself (EMAIL-16):
`lintian` reports nothing, `Depends` is discovered (libc6 present, no
hand-written or exact versions), man pages and changelog are gzipped, the
copyright file is installed, every directory is 0755 although the build runs
under `umask 002`, and a `lintian` finding (a stub first on `PATH`) makes
`package deb` exit non-zero with `build/packages/` empty.
It also checks libemail-client's series (EMAIL-328): the SONAME and package
names carry major.minor (`cmake/client_series.cmake`), every `-dev` path
carries it, `shlibs` asks for a minimum, the old names are not built, and a
CMake consumer builds against `find_package(email-client <series>)`.

Run via `./tests/functional/run_functional.sh`. The script:
1. Compiles and starts the mock server in background.
2. Runs `email-cli` with a temporary config pointing at the port the mock got.
3. Checks 5 assertions on the output.
4. Kills the server on exit (via trap).

### Mock IMAP server options

`tests/functional/mock_imap_server.c` is configured through the environment.
Besides `MOCK_IMAP_PORT`, `MOCK_IMAP_SUBJECT`, `MOCK_IMAP_COUNT` and the
CONDSTORE/QRESYNC switches:

| Variable | Effect |
|---|---|
| `MOCK_IMAP_PASSWORD` | `LOGIN` must present exactly this password, or the server answers `NO [AUTHENTICATIONFAILED]` and closes |

Without it every `LOGIN` is accepted, which means a wrong password is
indistinguishable from a right one and the product's own handling of a refusal
cannot be tested at all.

## Integration Tests (`tests/integration/`)

Runs a real Dovecot IMAP server as a process of its own (no docker, podman or compose;
needs `dovecot-imapd`, `openssl`, `nc`, `gcc` and a password-less `sudo`) with:
- Self-signed TLS certificate (openssl, `ssl_min_protocol = TLSv1.2`)
- Two seed emails pre-loaded into the mailbox

```bash
./manage.sh integration        # start Dovecot, seed it, run tests/integration (both scripts), assert output
```

`tests/integration/dovecot_env.sh` is the one Dovecot setup both scripts source.
Every file of a run (configuration, certificate, mail, log) is under
`build/tests/integration/work-<pid>`; the runtime directory (sockets, pid files)
is a private `mktemp -d` directory outside the checkout, so a default ACL of the
work tree cannot reach it (EMAIL-320, `tests/functional/run_dovecot_env.sh`).  The port is picked by the kernel, and the
exit trap stops that one process and removes only that directory, so agents
running the suite side by side share nothing.  A killed run leaves its directory
for `./manage.sh clean`.  Both Dovecot 2.3 and 2.4 configuration syntax are
written, by the installed version.

## Sanitizer and Valgrind runs of the whole test set (EMAIL-224)

`./manage.sh check-deep` (QA 2) runs the unit tests under Valgrind, the sanitizer run and the coverage measurement.
The functional and PTY suites start `email-cli`, `email-tui` and `email-sync` as
programs of their own, so a leak, overflow or use-after-free in them needs the
programs themselves instrumented.  Two verbs repeat that run; both need no
person, exit non-zero on a finding, and keep every log under `build/`.

| Verb | Build | What runs | Logs |
|---|---|---|---|
| `sanitize` | Debug, ASan + UBSan (`-DENABLE_UBSAN=ON`), every program, mock server and test | unit, functional, PTY suites, `integration` | `build/sanitize/asan.PID`, `ubsan.PID` |
| `memcheck` | Release, dynamic (`-DEMAIL_STATIC=OFF`, `-g`) | the same, every program started through Valgrind (`--leak-check=full --track-origins=yes --error-exitcode=1`) | `build/valgrind/TEST-PROGRAM.PID.log` |

How it works:

- The suites take the programs from `EMAIL_TEST_BIN_DIR` (default `bin/`);
  `run_functional.sh` also compiles its mock servers with
  `EMAIL_TEST_MOCK_CFLAGS`.  The PTY suites get the directory from `manage.sh`.
- Under Valgrind a program is ten to fifty times slower; no limit is scaled for
  it, the hang limits are generous enough.
- ASan and UBSan write a log (`log_path=`) only when they have a finding, so
  *any file* in `build/sanitize/` fails the run (`tests/sanitize/scan_logs.sh`),
  and the log is named in the output.  `UBSAN_OPTIONS` has `halt_on_error=1`.
- For Valgrind, `build/valgrind-bin/` holds each program as `NAME.bin` and
  `tests/sanitize/valgrind-program.sh` as `NAME`: whatever starts `NAME` (a PTY
  child, the daemon the TUI forks from its own directory) gets its own Valgrind
  process and log, named with the suite (`VG_TEST_NAME`).  The Release programs
  are linked static, and Valgrind sees no `malloc` of a static program, so this
  build is dynamic; `-DEMAIL_STATIC=ON` is restored by every other verb.
- `tests/sanitize/valgrind.supp` holds suppressions.  An entry is allowed only
  for a defect of a *system* library (named, with its version and the reason in
  the comment above it), never for this project's or the workspace libraries'
  code; today there is none.  `tests/functional/run_sanitize.sh` checks the
  verdicts with a deliberate leak and overflow, and the comment rule.
- Findings fixed so far are listed on the ticket (EMAIL-224).  One of them is
  `email-tui`'s SIGTERM handler, which called `exit()` (not async-signal-safe;
  a double free inside OpenSSL's cleanup when the signal landed in `free()`):
  `tests/functional/run_sigterm.sh` checks that it now leaves with status 143.
- The integration suites need Dovecot; where it is not installed the verbs say
  `NOT RUN` for them and carry on.  The container variant of the integration
  suite is the same per-agent Dovecot process since EMAIL-228, so there is no
  separate container run.

**The container integration test under a sanitizer: not run.**  `smtp_delivery` installs the shipped
package, a static program, into a fresh container; an ASan build cannot be
static and would need the sanitizer runtime and a copied build tree inside the
container (`tests/common/testenv.sh` has no push of a tree).  What that test
exercises, `email-cli send` over implicit TLS, is exercised by the functional
and PTY send suites against the mock SMTP server under both verbs.  The
long-term home of system-wide runs is the system-test project (`../policies/testing-model.md`);
the verbs are written so it can call them (exit status, logs in `build/`).

## Container integration test (`tests/integration/smtp_delivery.sh`, EMAIL-35, EMAIL-283)

The test uses real server software in an LXC container the test
creates itself, and installs the product from its package.  `smtp_delivery`:
Postfix (Debian package) listens for implicit TLS with a certificate the
container's CA store trusts; the `email-cli` .deb built from this tree is
installed next to it; `email-cli send` delivers a plain message and one with an
attachment into a local mailbox, which the test reads.  It also checks that a
certificate for another host name and a closed port are refused.  Nothing
leaves the container, and no `SSL_NO_VERIFY` is set.

```bash
./manage.sh package deb          # the package the test installs (build/packages)
cmake --build build --target tests-integration   # builds build/tests/integration/bin/*
build/tests/integration/bin/smtp_delivery   # one test, with a package under build/packages
```

Needs LXC and `sudo` for `lxc-*` on the container the run creates
(`email-cli-<purpose>-<pid>`; `tests/common/testenv.sh` has the five
functions `testenv_create/install/push/exec/destroy`, the container is removed
by the test's `trap`, also on failure).  A missing tool is a failure.  The
test is not part of `./manage.sh check`: it needs a package and a container.

**What has no container test: Gmail.**  The Gmail branch talks to Google's API,
there is no Gmail to run in a container and no test may use a public service
(`../policies/testing-model.md`); it is covered by the functional suite against
`mock-gmail-server`, and that is all it is: "tested against a mock", not
"tested against a real server".  The environment variables `GMAIL_TEST_NO_CLIENT_ID`,
`GMAIL_TEST_TOKEN_URL`, `GMAIL_TEST_TOKEN` and `GMAIL_API_BASE_URL` are test
hooks of the programs (read in `platform/posix/endpoints.c`) that ship in the
product so the functional and PTY suites can point it at the mock; this test
does not use them.

## PTY-based TUI Tests (`deps/libptytest`, submodule)

`libptytest` is a reusable C library for automated testing of terminal programs.
It opens a pseudo-terminal, forks/execs the program under test, sends keystrokes,
and inspects a virtual screen buffer.

### Where the library comes from

`deps/libptytest` is a **git submodule** pinned to a release tag of the
libptytest repository (now v0.1.12.113), not a copy.  Clone with
`--recurse-submodules`, or run `git submodule update --init` in an existing
checkout.  It is built through `add_subdirectory()` (library only) and the PTY
suites link the static target `ptytest::ptytest_static`, so they carry no
run-time dependency on it.

The library's own test suite and release gates run in its repository
(`./manage.sh check` there), not in this one.  To move to a newer release:

```bash
git -C deps/libptytest fetch --tags
git -C deps/libptytest checkout vX.Y.Z.N   # the release tag
git add deps/libptytest && git commit
```

### Whole-screen tests of the TUI (EMAIL-34)

`test-pty-screens` (`./manage.sh pty screens`) reaches each view of `email-tui`
through the keys a user would press and compares the whole screen with a
picture of the text and a style map (attributes, foreground and background
colour per cell), plus the cursor.  The inventory of the views is
`docs/spec/tui-elements.md`.  To add or change a view, add a `VIEW(...)` line
to `tests/pty/test_pty_screens.c`, record it with

```bash
cd build && SCREENS_RECORD=$PWD/screens-record.txt ./tests/pty/bin/test-pty-screens \
    $PWD/../bin/email-tui ./tests/pty/mock-imap-server
```

review the picture against the specification, and put it into
`tests/pty/screens_expected.h`.  A recorded picture is a snapshot, not a
verdict: it must be read before it is accepted.

### Key API

```c
PtySession *s = pty_open(80, 24);
const char *argv[] = { "bin/email-cli", NULL };
pty_run(s, argv);
pty_wait_for(s, "message(s)");             /* wait for text (pty_hang.h) */
pty_row_contains(s, 23, "↑↓=step");       /* check last row */
pty_cell_attr(s, 23, 2) & PTY_ATTR_REVERSE /* check reverse video */
pty_send_key(s, PTY_KEY_ESC);
pty_close(s);
```

### VT100 subset

The parser handles cursor positioning (`CSI H`), screen/line erase
(`CSI 2J`, `CSI K`), SGR attributes (bold, dim, reverse), and 24-bit
colour sequences (parsed but not stored).  This covers the escape
sequences used by `email-cli`'s TUI.

### Assertion macros (`pty_assert.h`)

```c
ASSERT_ROW_CONTAINS(s, row, "text");
ASSERT_CELL_ATTR(s, row, col, PTY_ATTR_REVERSE);
ASSERT_SCREEN_CONTAINS(s, "text");
ASSERT_WAIT_FOR(s, "text");
```

---

## Result files and the verbs (EMAIL-233)

`test`, `functional`, `pty`, `integration`, `valgrind` and `coverage` write
`build/result/<verb>.result` (policies/manage-sh-model.md, *The result file*): the
file is deleted when the verb starts, written as `status: running` at once and
written again, final, on every way out (success, a failed suite, a failed build, a
signal).  One `suite:` line per suite (`unit`, `run_functional` and each declared
functional script, each PTY label, `run_integration`, `run_local_dovecot`) with the
assertions its runner counted; the log of each suite is
`build/result/log/<verb>-<suite>.log`.  Every suite runs, then the verb exits
non-zero if any failed.  Nothing is skipped: a missing tool (Dovecot, Valgrind,
lcov) or a runner's exit 77 fails the verb.  An unknown verb prints the usage to
stderr and exits 2.  `integration` runs both scripts of `tests/integration`;
there is no `integration-local`, `valgrind-all` (now `memcheck`, a verb of this
project) verb for the container test (it is a ctest test, not a verb).

`coverage` builds one instrumented tree and runs every suite once.  The counters
of each kind are in a directory of their own (`GCOV_PREFIX`):
`build/coverage/unit/`, `functional/`, `pty/` and `integration/` hold only the
`.gcda` that kind's suites wrote; the `.gcno` stay in the build tree.  Nothing is
zeroed between the kinds.  A counter a program wrote beside its object (started
with a cleared environment) is moved to that kind's `_stray/`.  The result file
has one `scope:` line per kind.  `run_functional`, the PTY suites and the
integration scripts are the black-box kinds; the declared functional scripts that
build packages are not part of the run, because they would replace the
instrumented tree (they run in `functional`).

**Unit scope (EMAIL-331, EMAIL-336).**  The target is 80% unit line coverage per
product file and in total (90.2% in total at EMAIL-336).  The unit tests reach
the interactive screens (`screen_*.c`) three ways: keys on a pipe
(`tests/unit/test_email_service_ui.c`, the list and its bulk actions called
in-process), email-tui in a child on a pseudo-terminal against the mock IMAP and
Gmail servers (`tests/unit/test_main_tui_mail.h`), and the service functions
called against the same mocks.  The one exception is
`platform/posix/html_medium.c` (3 lines): the unit runner links
`tests/unit/html_medium_stub.c` in its place, because the real medium asks the
terminal for the width of a character; the PTY suites run it.

## The work queue (EMAIL-319)

The functional and PTY steps of `manage.sh` run through one queue each:

- **Items:** one test group is one item: a PTY suite, `run_functional`, or one
  declared functional script. The unit tests are one item (they share the
  `test-runner` fixture home) and the integration scripts stay serial (one
  real Dovecot).
- **Workers:** `MANAGE_JOBS` (default `nproc`) workers each take the next item,
  the heaviest first (the seconds of the previous run, `build/queue-weights`),
  until the queue is empty. No devboard is needed.
- **Output:** a worker writes an item's output to a file of its own and, when
  the item ended, appends it whole to `build/result/log/<verb>-<item>.log` and
  the console under a lock; the output of two items never mixes.
- **Resources:** an item that shares something carries a mark
  (`queue_add NAME NEEDS ...`); two items of one mark never run at once. The
  declared functional scripts carry `tree` (they build and package in the
  checkout and replace `bin/`, whose programs run_functional executes), so they are a
  second queue that starts when `run_functional` has ended, and run one at a time.
- **Verdict:** the sum of the items, in registration order, in the same
  `build/result/<verb>.result` as a serial run (`MANAGE_JOBS=1` is the serial run).
- **Timing:** the console lists the seconds and verdict per item and the wall
  time of the step; the verb's wall time goes to `build/timing.log`.

### Proof of the queue (EMAIL-322, commit 9259e05)

Serial run (`MANAGE_JOBS=1`) against parallel runs (8 workers) of the same
commit; the lists compared are the `suite:` lines of `build/result/<verb>.result`
(name, verdict, assertions, failed) and the test names in the item logs.

| step       | serial | parallel (par1) | parallel (par2) |
|------------|--------|-----------------|-----------------|
| unit       | 350 s  | 358 s, 353 s    | 360 s           |
| functional | 744 s  | 643 s           | not repeated    |
| pty        | 3206 s | 985 s           | 980 s           |

- unit, pty: the suite lists, verdicts and assertion counts of serial, par1
  and par2 are equal (pty: 14 suites, 6094 assertions, 0 failed); the 790
  test names of the logs are equal in all runs.
- functional: serial and par1 are equal (owner limit, 2026-11-21: no run may
  take an hour, so par2 and par3 of the functional and unit steps were not made).
- No difference was found, so no shared resource needed a new mark.  The
  marks in use are `tree` (the declared functional scripts) and the unit
  suites being one item (shared `test-runner` fixture home).
- The unit item is one item, so its time does not change.

## Coverage Requirements

`./manage.sh coverage` measures **line coverage of product code only**
(`src/`, `libemail/src/`, `libemail-client/`; never `tests/`, never libptytest or
other libraries).  It **holds no threshold** and fails only when a suite fails
(or a counter file is invalid).  The thresholds (unit, external, all) are the
devboard's configuration (policies/testing-model.md, *Coverage*), which judges
them from the raw counters.  `tests/functional/coverage_capture.sh` makes the
tracefiles `build/coverage-<kind>.info`, `build/coverage-external.info` and
`build/coverage.info`; `external` and `all` are unions per line.  The verb prints
the per-file figures of everything and the figure of each kind.

**Invalid counter files (EMAIL-119).**  A coverage-built program that is killed
while it writes its `.gcda` at exit leaves a truncated file, and `lcov` then
fails the whole report ("not a gcov data file").  The coverage run sets
`PTYTEST_CLOSE_GRACE_MS` (default 3000) so libptytest lets a child that is on
its way out finish before it signals it, and then runs
`tests/functional/gcda_check.sh`, which names every file without the gcov magic,
removes it so the report can still be made, and fails the run.

**Fault injection (EMAIL-139).**  The failure branches a healthy peer never
reaches are driven on purpose, in the unit runner:

- `tests/common/fault_alloc.[ch]`: the runner is linked with
  `-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc`, so `fault_alloc_arm(k)` makes
  the k-th allocation of product code (not of OpenSSL or libc) fail.  The
  "every allocation failing in turn" sweeps (`test_fault_injection.c`,
  `test_store_state.c`, `test_gmail_auth.c`) arm k = 1, 2, ... until a run passes
  without the failure firing, assert that each injected failure is a clean
  error return, and rely on the leak checker for the error paths' cleanup.
  Allocations by `asprintf`, `strdup` and `open_memstream` are libc-internal and
  are not injectable; those branches stay uncovered by design.
- `tests/unit/test_fault_injection.c`: a forked loopback peer that resets,
  stalls, speaks garbage or hangs up (TLS and plain), and a 40 ms `SIGALRM`
  without `SA_RESTART` to interrupt blocking reads, polls and handshakes
  (EINTR).  These found that `net_connect()` and `net_close()` could kill the
  process with SIGPIPE when the server had hung up; both now block it.

**Recorded figures (EMAIL-120).**  Each `./manage.sh coverage` run prints one line
(`DATE COMMIT unit=… functional=… combined=… functions=…`) and keeps it in
`build/coverage-summary.txt`; a figure quoted anywhere is such a line, with its
date and commit.  The release record, one row per release, is appended to this
table when a release is tagged (copy the line of the last run on that commit):

| Date | Commit / release | Unit | Functional + PTY | Combined | Functions |
|------|------------------|------|------------------|----------|-----------|
| 2026-10-16 | baseline (before EMAIL-112..117) | 79.2% | 80.2% | 89.7% | 98.7% |
| 2026-10-17 | c74cca59df85 (after EMAIL-119) | 80.1% | 82.2% | 92.3% | 98.7% |
| 2026-10-19 | efbff31f163f (after EMAIL-139) | 80.4% | 82.8% | 93.0% | 99.2% |

`libemail-client/src/` alone (the library the goal of EMAIL-139 names), combined
functional + PTY + unit, line coverage: 93.2% before EMAIL-139 (net_tls.c 81%,
compose_service.c 89%, gmail_auth.c 90%), 95.4% at efbff31f163f.  The goal is
95%; the lines left are allocations by `asprintf`/`strdup`/`open_memstream`
(libc-internal, not injectable) and the IMAP/Gmail paths that need a server.

The published badges are the combined figure and the functional + PTY figure,
both line coverage over the same code.

| Scope | Expectation |
|-------|-------------|
| `libemail/src/core/` + `libemail/src/infrastructure/` combined | >90% line coverage |
| `libemail/src/domain/` | best-effort |
| `src/main.c` | best-effort (wiring code) |

Known uncoverable lines in `setup_wizard.c`: TTY manipulation branches
(`tcgetattr`/`tcsetattr` inside `hide && is_tty`) require a PTY to test.
These 6 lines are excluded from the >90% target by convention.

## CI and the library submodules

The workflows in `.github/workflows/` check out with `submodules: recursive`.
libtuikit and libptytest are public (GPL-3.0), so the default `GITHUB_TOKEN`
fetches them and no deploy key or secret is needed. Functional phase 101 fails
when a workflow's checkout step lacks the option.
