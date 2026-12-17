# User Story: Cron Setup

## Summary
As a user, I want to install an automatic background sync that runs periodically via
my user crontab, without needing sudo or system access.

## Invocation
```
email-sync cron setup
```

## Behaviour
1. Reads `sync_interval` from config (minutes between syncs).
2. If `sync_interval` is not configured (≤ 0), defaults to 5 minutes, saves the
   default to config, and informs the user.
3. Checks the current user crontab for an existing `email-sync` entry.  A user
   without a crontab has an empty one; when `crontab -l` fails otherwise, the
   command stops with its exit status and message and writes nothing.
4. If an entry already exists, prints a message and exits without modifying the crontab.
5. Otherwise, adds a new crontab entry:
   `* * * * * /path/to/email-sync --scheduled >> ~/.cache/email-cli/sync.log 2>&1`
   (EMAIL-351: a fixed one-minute beat; the interval is not in the line.  At each beat
   `email-sync --scheduled` reads `SYNC_INTERVAL` from the configuration (the shortest
   positive one of the accounts) and syncs only when that many minutes have passed since
   the time recorded in `last_scheduled_sync` of `~/.local/share/email-cli/ui.ini`; so a change of the
   configuration takes effect at the next beat, with no `cron remove` and `cron setup`.
   A line of an older version with a baked-in `*/N` is replaced by `cron setup`.)
   where `/path/to/email-sync` is resolved from `/proc/self/exe` (Linux) or `argv[0]`.

## Example Output (new installation)
```
sync_interval not configured; using default of 5 minutes.
Cron job installed: * * * * * /usr/local/bin/email-sync --scheduled >> ~/.cache/email-cli/sync.log 2>&1
```

## Example Output (already installed)
```
Cron job already installed (it runs every minute and email-sync applies SYNC_INTERVAL from the configuration).
```

## Exit Codes
- `0` success or already installed
- `1` error (e.g., `crontab` command not found, or the crontab cannot be read or written)
