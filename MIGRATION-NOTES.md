# Migrate to btrc's restructured standard library (Wave 10)

## What changed

41 of the 43 `.btrc` sources went through btrc's migration codemod (`python3 -m src.devex.migrate`); 21 were then finished by hand, with `tests/mutations/default.nix`. The manifests, `src/btrc.lock`, the native headers and the other Nix files are unchanged.

Codemod:

- Imports moved: `Library.FileSystem.Userspace*` and `IUserspaceFileSystem` to `Library.System.FUSE.*`, `Library.GUI.*` and `Library.App` to `Library.UI.Native.*`, `Library.Tray` to `Library.UI.Native.Tray`, `Library.HTTP` to `Library.Net.HTTP`, `Library.Digest` to `Library.Crypto.Hash`, `Library.Crypto.Base64` to `Library.Core.Bytes.Base64`, `Library.Callback` to `Library.Interop.Callback`, and `Library.FileSystem`, `Library.IO`, `Library.Process`, `Library.Platform`, `Library.Console`, `Library.CLI` to `Library.System.*`. Imports of prelude modules (`Vector`, `Map`, `Bytes`, `JSON`, `Timer`, `DateTime`, and `Strings` since the improved codemod of btrc `8525f5920`) are gone.
- `.len`, `.len()`, `.length()` and `.count()` on collections are now the `.length` property.
- `a.equals(b)` is now `a == b`, and `new Vector<T>()` / `new Map<K, V>()` are `[]` / `{}`.

By hand:

| Old | Now | Where |
| --- | --- | --- |
| `int main(int argc, char** argv)` with `CLIArgs(argc, argv)` | `int main(Vector<string> given)` with `CLIArgs.from(given)` (the constructor is private now) | `src/Main.btrc`, `src/testing/FakeDrive.btrc`, and 14 test programs under `tests/` |
| `argc` / `argv[1]` / `argv[2]` | `given.length` / `given.get(0)` / `given.get(1)` | `src/ask/Ask.btrc` |
| `JSONValue.size()` | `.length` | `src/push/Push.btrc`, `src/remote/DriveFile.btrc`, `src/remote/DriveApi.btrc` |
| `JSONValue.readFile(path)` | `Path.readJSON(path)` | `src/engine/Readers.btrc`, `src/remote/DriveApi.btrc` |

`StoreFile.size()` and the other `size()` methods the codemod flagged are this repository's own and stay.

### The mutation tests quote the source

`tests/mutations/default.nix` cuts exact lines out of the client with `substituteInPlace --replace-fail`. Four of the lines it quotes were rewritten by the codemod, and two of its replacement texts used `.length()` and `.len()`, which no longer compile. All six now match the migrated source:

| Rule | Quoted text now |
| --- | --- |
| a not-downloaded file is never handed to the kernel | `probe.attribute("state") == "cloud" && !self.unguarded;` |
| a program reads only so much without a yes | `return use.files.length > self.budgetFiles \|\| ...` |
| a file deleted here while its new content is on its way | `if (self.flight != null && id == self.flightId) { return false; }` |
| a store in another format is not opened | `if (written != f"{StoreFormat.current()}")` |
| a piece that arrived is measured where it lies (replacement) | `FileSystem.readBytes(path).length` |
| starting reads the folders (replacement) | `entry.length` |

A script checked every `cut` in the file against `src/`: each quoted text is there. One (`worked > 0 && MonotonicClock.milliseconds() >= until`) occurs twice in `engine/Uploader.btrc`, as it already did on `main`. The same check passes after the refresh with btrc `8525f5920`: all 18 quoted texts are in `src/`.

## What was checked

Through the Python reference compiler of btrc `8525f5920` (main plus the stdlib and codemod fix pass) on macOS aarch64, with `--target linux-aarch64`. Linux headers came from a scratch sysroot: symlinks to the glibc and kernel-header store paths this Mac already holds. That type-checks and lowers the Linux providers (FUSE, the tray's D-Bus client, sockets) and reads `store/Native.h` and `door/Channel.h` against real Linux headers. It compiles and links nothing.

| Entry | btrc `a299d644c` | btrc `8525f5920` |
| --- | --- | --- |
| `src/Main.btrc` (`drive`) | transpiles, no diagnostics | transpiles, no diagnostics |
| `src/testing/FakeDrive.btrc` | transpiles, no diagnostics | transpiles, no diagnostics |
| `tests/remote/Main.btrc` (`unit-remote`) | transpiles, no diagnostics | transpiles, no diagnostics |
| `tests/store/Main.btrc`, `tests/store/Contract.btrc` | transpile, no diagnostics | transpile, no diagnostics |
| `tests/{convergence,crashes,door,held,held-placed,module,pinning,placement,profile,readers,refusals,writes}/Main.btrc` | transpile, no diagnostics | transpile, no diagnostics |
| `tests/planner/Main.btrc` (`unit-planner`) | stops in the stdlib: `fileno` undeclared in `System/FileSystem/Unix/PosixIO.h` | transpiles, no diagnostics |
| `src/status/Tray.btrc` | stops in the stdlib: `Interop/DBus/DBusCookie.btrc` does not import `Bytes` | transpiles, no diagnostics |
| `src/ask/Ask.btrc`, `src/status/Window.btrc` | stop in the stdlib: `Interop/Callback/Callback.btrc: native union values require native-type lowering` | transpile, no diagnostics |
| `tests/dialog/Main.btrc`, `tests/tray/Main.btrc` | need libvncclient's header for the testkit, which this Mac does not have | the same; with the testkit's `vnc.h` reduced to its signatures, both transpile with no diagnostics |

The three stdlib defects the first pass found (the `_GNU_SOURCE` define in `System/FileSystem/btrc.toml` that missed `Unix.IOHostProvider`, the missing `Bytes` import in `DBusCookie.btrc`, and `Interop.Callback` on glibc) are fixed in btrc's fix pass, with the same changes the first pass tried in a scratch copy for the first two. Rerun over this branch, the improved codemod changes only the fifteen redundant `Strings` imports.

`tests/planner/Main.btrc` also transpiles for macOS. Compiled with `cc -std=c11` and run there, it prints `PASS: the sync rules`, with both btrc revisions.

## What was not checked

- No C was compiled or linked for Linux, and no VM scenario was run. `ci/checks.sh vm` needs KVM and the new btrc as the flake input.
- `vm-mutations` was not run. The quoted texts were matched against the source by script; that the six mutants still fail at the step each rule names is unproven.
- `nix/package.nix` still gives the window programs `gtk4` and `libx11`, and the tray `dbus` ("Library.Tray binds libdbus-1"). The new stdlib's manifests ask pkg-config only for `wgpu-native` on Linux and carry their own D-Bus client, so those inputs and that comment are probably stale. Only a Linux build can confirm it.
- `PLAN.md` names the old modules (`Library.FileSystem.Userspace`, `Library.GUI`, `Library.Tray`) where it tells the history. It was left as written.

## Remaining steps

1. Bump the `btrc` flake input to the revision that lands the restructured stdlib with the fix pass (`nix flake update btrc`) and commit `flake.lock`.
2. `make lint` (`nix flake check --no-build`).
3. `make unit` (`ci/checks.sh unit`: `unit-planner`, `unit-remote`).
4. `make vm` on a Linux machine with KVM (`ci/checks.sh vm`: the fifteen `vm-*` checks, `vm-mutations` among them).
5. Drop the stale build inputs from `nix/package.nix` if the build no longer needs them.

## Merge order

This repository is a flake input of schiffy91/nixos. Merge this branch before the nixos migration bumps its `drive` input, and after btrc lands with the fix pass, which carries the three stdlib fixes.
