# drive

Native Google Drive sync daemon, Linux FUSE mount, and desktop status UI written in [BTRC](https://github.com/schiffy91/btrc) with on-demand downloads, pinned folders, and 0.02% idle CPU usage.

## What ships

- `drive-door` serves the Linux FUSE mount (`~/Drive`) with no network access and stays mounted across NixOS switches (`restartIfChanged = false`), while `drive-engine` handles sync, parallel uploads and downloads, resumable upload sessions, and per-reader download budgets.
- A rolling 24-hour mass-deletion brake persists local and remote deletion counts across restarts (`--delete-window 86400`, `--delete-limit 50`, or more than 3 items exceeding 10% of the tree) and pauses deletions until reviewed. Restore or approve individual items over IPC with `drive keep-item PATH` and `drive allow-delete-item PATH` (or from the Status window), or act on the whole batch with `drive keep` and `drive resume`.
- State files and journals use atomic writes with `F_FULLFSYNC` or `fsync` plus parent-directory `fsync` and startup `.settling-*` recovery. File names pass through C11 UAX #15 Unicode NFC normalization (`src/store/UnicodeNfc.h`) and UTF-8 codepoint-safe truncation (`<= 240` bytes).
- Local sockets (`door.sock`, `engine.sock`) are locked to mode `0600` inside `0700` runtime directories with peer UID verification via `SO_PEERCRED` (Linux) and `getpeereid` (macOS). OAuth tokens live in `0700`/`0600` `~/.config/drive/credentials.json`, Drive file IDs and relative paths are strictly validated, and transport is HTTPS-only (`curl --proto =https --proto-redir =https`, passing URLs and headers via private `0600` config files so secrets never appear on argv).
- Includes a native Status window (`drive-status`), system tray (`drive-tray`), reader download prompt (`drive-ask`), and a KDE Dolphin pin/unpin context menu plugin.

## Quick start

Enable the NixOS module:

```nix
{
  inputs.drive = {
    url = "github:schiffy91/drive";
    inputs.nixpkgs.follows = "nixpkgs";
    inputs.btrc.follows = "btrc";
  };

  imports = [ inputs.drive.nixosModules.default ];
  services.drive = {
    enable = true;
    user = "me";
    pinned = [ "Documents" ];
  };
}
```

Then sign in once as that user with a Desktop OAuth client ID from your Google Cloud project (with Google Drive API enabled, plus Cloud Pub/Sub and Workspace Events APIs if using `drive push`):

```sh
drive auth --client client_secret.json
```

You can also pass `--client-id ID --client-secret-file FILE` (or enter the secret at a hidden prompt) or import an rclone remote via `drive auth --rclone FILE`. Tokens save with mode `0600` inside `0700` `~/.config/drive`, and the Drive mounts at `~/Drive`. On hosts with an ephemeral root, persist `services.drive.statePaths` (`/var/lib/drive` and `~/.config/drive`).

`drive-door` and `drive-engine` run as system units so suspend freezes user processes before the FUSE server. Full module options live in [`nix/module.nix`](nix/module.nix).

## Common commands

| Command | What it does |
| --- | --- |
| `drive auth` | Sign in via browser OAuth and store `0600` credentials in `~/.config/drive` |
| `drive status` | Show online state, queued uploads/downloads, and waiting reasons |
| `drive held` | List deletions paused by the rolling 24-hour delete brake |
| `drive keep-item PATH` | Restore one specific held deletion without changing other held items |
| `drive allow-delete-item PATH` | Approve deleting one specific held item without releasing the rest |
| `drive keep` / `drive resume` | Restore all locally deleted held items, or let the whole waiting batch proceed |
| `drive pin` / `unpin` / `place` | Keep a folder downloaded, unpin it, or place it on another volume |
| `drive readers` | Inspect or answer programs blocked from triggering on-demand downloads |
| `drive pause` / `unpause` | Pause or resume pinned downloads |
| `drive verify [FOLDER]` | Check store bookkeeping or compare downloaded files against Drive checksums |

## Verification

All checks run against in-memory `drive-fake` with no live Google Drive traffic:

| Command | What it runs |
| --- | --- |
| `make unit` | `ci/checks.sh unit`: `unit-planner`, `unit-remote`, and `unit-security` (socket UID/mode, path traversal, NFC/UTF-8 truncation, `.settling-*` recovery, and per-item IPC) |
| `make vm` | `ci/checks.sh vm` (needs KVM): 15 NixOS VM scenarios (`store`, `door`, `writes`, `crashes`, `held`, `refusals`, `convergence`, `mutations`, and UI/module checks) |
| `make qa` | `./build/drive-qa`: declarative QASuite covering all 8 UI states, 32 transitions, 200-step monkey, scroll and 60-step live resize sweeps, and 1.5 s idle CPU check |
| `make lint` | `nix flake check --no-build` |

`make testkit` links BTRC's test kit at `tests/testkit` for local development.

## Platforms and status

The FUSE mount (`drive-door`), `drive-engine`, NixOS module (`services.drive`), and flake packages target Linux (`x86_64-linux` and `aarch64-linux`). On macOS, the native Status window, store/IPC/OAuth durability primitives (`F_FULLFSYNC`, `getpeereid`, `proc_pidpath`), security contract tests, and declarative QA suite (`make qa`) build and run natively; the FUSE mount is Linux-only.

Architecture notes and measurements are in [`PLAN.md`](PLAN.md). Open work is tracked in [GitHub issues](https://github.com/schiffy91/drive/issues).
