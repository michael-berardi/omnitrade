<!-- update-contract: v1 -->

# Updates

OmniTrade checks for newer stable releases so you can stay current with one action, while keeping network activity minimal and anonymous. Automatic installation is always opt-in.

## What Is Sent

At most once every 24 hours, OmniTrade sends **one anonymous HTTPS GET request**:

- **URL:** `https://api.github.com/repos/michael-berardi/omnitrade/releases/latest`
- **Header:** `User-Agent: omnitrade-update-check`
- **Body / identifiers:** none. No user ID, machine ID, current version, OS details, pack names, signal names, or usage telemetry are sent.

Only stable semantic versions (`x.y.z`) strictly newer than the running version trigger a notice. Drafts and prereleases are ignored.

## CLI (`omnitrade`)

- **Background check:** Runs asynchronously on interactive TTY commands (never on `--json`, non-TTY, or `CI`). Never blocks command startup or exit; failures are recorded in the local state file without noisy stderr output.
- **Notice:** Shown at most once every 24 hours per version on stderr after your command finishes:
  ```text
  omnitrade <new> available (you have <current>) · run: omnitrade update
  turn on automatic updates: omnitrade update --auto on · skip: omnitrade update --skip
  ```
- **Commands:**
  - `omnitrade update` — shows release notes, verifies the platform binary (such as `omnitrade-macos-arm64` on macOS (Apple Silicon)) against `SHA256SUMS`, atomically swaps the binary (keeping one rollback copy), and optionally offers to enable automatic updates. If installed via a package manager (such as Homebrew), prints the package manager upgrade command instead of overwriting managed files.
  - `omnitrade update --check` — checks now without installing (exit `0` up to date, `10` update available, `1` check failed with cause).
  - `omnitrade update --skip` — hides notices for the latest version until a newer release is published.
  - `omnitrade update --auto on|off|status` — enables, disables, or inspects automatic background updates (`--auto off` removes stored update state).
  - `omnitrade update --rollback` — restores the previous binary (`omnitrade.prev`).

## Desktop App (`OmniTrade`)

- **Background check on launch:** Runs asynchronously after startup without blocking the window or opening any listening socket.
- **Update banner:** When a newer stable release is available (and not skipped), a non-modal banner appears in the app showing:
  - `OmniTrade <new> is available — you have <current>` and short scrollable release notes.
  - Actions: **Install Update**, **Remind Me Later**, and **Skip This Version**.
  - Opt-in checkbox: **Automatically download and install updates in the future** (unchecked by default).
- **Settings → Updates:** Reachable from the sidebar **System** block:
  - **Check for updates automatically** (on by default)
  - **Install updates automatically** (off by default)
  - Current version and **Check Now** button
- **macOS (Apple Silicon) installation:** Downloads `OmniTrade-<version>-macos-arm64.zip` (signed and notarized `.app` bundle) into a temporary directory, verifies its SHA-256 digest against the release's `SHA256SUMS`, extracts the bundle, verifies its signature with `codesign --verify --deep --strict`, and atomically replaces the running `.app` bundle while keeping one `OmniTrade.app.previous` copy. Temporary directories are always removed on both success and failure. When you click **Install Update**, the app swaps and relaunches immediately; when automatic updates are enabled, the verified update is staged in the background and applied on quit so running work is never interrupted.
- **Windows and Linux installation:** Clicking **Install Update** opens the GitHub release page in your default browser so you can download the signed installer or archive for your system.

## Rollback & Cleanup

- **CLI:** Keeps at most one prior binary (`omnitrade.prev`). Run `omnitrade update --rollback` to restore it. Stale rollback copies are automatically removed after 7 days.
- **macOS Desktop:** Keeps at most one prior bundle (`OmniTrade.app.previous`) alongside the installed bundle. To roll back manually, quit OmniTrade and rename `OmniTrade.app.previous` back to `OmniTrade.app`. The `.previous` copy is automatically removed once the new version has launched successfully (or after 7 days).
- **Logs:** Background update events are appended to a single bounded log file capped at 256 KB.

## Opting Out

Update checks are disabled automatically when:

- `OMNITRADE_NO_UPDATE_CHECK=1` is set in the environment.
- `CI` is set in the environment.
- **Settings → Updates → Check for updates automatically** is turned off (persisted in the state file).
- For the CLI, stdout/stderr is not a TTY or `--json` output is requested.

## State File Locations

The CLI and desktop app share the same per-user state and log files (atomic writes, `0600` permissions on POSIX):

| Platform | State file | Bounded log (≤ 256 KB) |
| --- | --- | --- |
| macOS | `~/Library/Application Support/OmniTrade/update.json` | `~/Library/Application Support/OmniTrade/update.log` |
| Linux | `$XDG_CONFIG_HOME/omnitrade/update.json` (fallback `~/.config/omnitrade/update.json`) | `$XDG_CONFIG_HOME/omnitrade/update.log` |
| Windows | `%APPDATA%\OmniTrade\update.json` | `%APPDATA%\OmniTrade\update.log` |

## Testing Aid

To preview the desktop update banner without making network requests or modifying installed files, set `OMNITRADE_FAKE_UPDATE=<x.y.z>` (for example `OMNITRADE_FAKE_UPDATE=9.9.9`) before launching `OmniTrade`. This environment variable only synthesizes the check result and skips actual downloads and bundle replacement.

### Desktop update trust checks (macOS)
Before replacing the app, the downloaded bundle must (1) match its SHA-256 line in the release's `SHA256SUMS`,
(2) be signed by the same Apple Developer ID team as official builds (`codesign -R`; release builds set
`-DOMNITRADE_UPDATE_TEAM_ID=<team>`), and (3) pass Gatekeeper (`spctl --assess`, i.e. notarized). Any failure leaves
the current version in place and shows the cause.
