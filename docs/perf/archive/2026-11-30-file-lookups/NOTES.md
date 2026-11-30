# File lookups: one host question a path part, directory listings kept (2026-11-30)

The stream baseline's third cost (`../2026-11-30-bench-stream-baseline/`): `NtQueryFullAttributesFile` on a level file
and on a missing one, and a level file opened and closed, took about 60 us a call (0.25 ms a frame for 4).

## What the code did

- `FileSystem::Resolve` asked the host whether each part of the path exists (`std::filesystem::exists`); a part not
  there as written was looked for, ignoring case, by listing its whole directory (`directory_iterator`), every time:
  every missing file, and every name a title writes in another case than the disc (common on case-sensitive hosts).
- Then `QueryFullAttributes` asked again whether the file exists and then its attributes (`StatOf`), and `OpenPath`
  asked whether it exists, whether it is a directory, and once more whether it is a directory after opening: three
  to four host questions where one answers all.

## The change

- `Resolve` asks the host once a part (`HostFileStat`: existence, directory, times, size) and gives what it found at the
  last part (`HostEntry`); `QueryFullAttributes` answers from it (one host question for a file at the device's root, a
  missing one adds the directory's last write time), `OpenPath` takes existence and kind from it.
- A part not there as written is looked up in its directory's names, listed once and kept (lower case -> name on the
  host) with the directory's last write time and the layer's count of its own changes (`HostChanged`, directory
  creation): listed again when the host changed the directory (another program made or removed a file) or the layer
  did. Cleared by `Reset`. `listings_made()` counts the listings.

## Tests (sys_object_tests, `FileLookupTests`; every earlier file test unchanged and passing)

- A file as written and in another case, a directory: same answers (size, attributes).
- A missing name asked ten times: not found, its directory listed at most once.
- A missing directory: path not found.
- A file made on the host after it was found missing: found; removed on the host: missing again, in either case.
- A file made by the title (create), opened in another case, deleted on close: gone.
- A directory opened as one, a file refused as a directory, a missing file refused to open.
- ctest without the bench (39 tests) passes on 0x3F00.

## Not measured yet

`sys_object_tests --bench-files` (written, not run): ns and host allocations a call for an attribute query on a file
there, in another case, missing, and an open + close, median of 7 passes of 2000 calls. To run before and after with
the stream scene's A/B once benchmark runs resume.
