# User data stays in Documents; a one-time copy of the ReXGlue v0.8 folder

Decision (owner, 2026-12-19): every port keeps its user data where ReXGlue v0.10 puts it, `Documents\<app name>`. The
Simpsons port on its in-repo v0.8 SDK had moved it to the local application data folder (`%LOCALAPPDATA%\<app name>`)
to keep OneDrive away from saves and the shader cache. Option rejected: moving every port to LocalAppData (it moves
every other port's saves).

## Change

- `any360::sys::CopyLegacyUserData(legacy, current)` copies each file `current` lacks, at the same relative path.
  It never overwrites and never deletes. After a run without a failure it writes `.any360-legacy-copy-done` into
  `current`, so a save the player deletes later is not brought back. A run with a failure writes no marker and
  retries what is missing at the next start.
- `LegacyUserDataFolder(root)` maps a root under the Documents known folder to the same relative path under
  LocalAppData (Windows only).
- `StartSystemFromSettings` runs both before the system starts (before the content, profile and cache mounts). It
  logs each file copied, each failure, and a summary line.

## This machine

`%LOCALAPPDATA%\simpsons` (8.2 MB) holds `B13EBABEBABEBABE\45410809` (the profile's save content and its headers)
and `cache\shaders`. `E:\Documents\simpsons` does not exist yet. The first Simpsons start on Any360 copies it all.

## Test

`sys_user_data_copy_tests` builds a temporary tree and checks:
- the copied files' bytes and folders, an existing file left untouched, the legacy folder unchanged;
- the marker, and no copy back after a deletion;
- no legacy folder: no marker;
- the folder mapping, including a root outside Documents.

Cost: one marker check a start once done; the copy itself is a one-time file copy (8.2 MB here).
