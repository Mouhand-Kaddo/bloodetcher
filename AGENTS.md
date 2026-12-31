# Working on BloodEtcher

This app erases disks. Never write to a real `/dev` node, unmount or eject anything on this machine.

- `tools/setup` once, then `tools/check` runs every lint, rule and test. The commit hook and CI run the same command.
- Try changes with `tools/practice`: files in `practice/` stand in for drives.
- Root and block-device behaviour is tested only in a throwaway sandbox: `tools/test-block-devices`.
- On Windows, `tools/check.ps1` and `tools/practice.ps1` do the same. `tools/test-disks.ps1` tests the real writer on virtual disks it makes itself, and `tools/test-install-stick.ps1 ISO` and `tools/test-run-from-stick.ps1 ISO` make Windows sticks there. Never write to a `\\.\PhysicalDrive` by hand.
- `std.path` functions without `_in` know only Unix paths. Pass `std.path.host_flavor()` to the `_in` ones for real files.
- `tools/test-boat` runs the package tests in parallel sandboxes.
- Blood is new and changes often. Look things up instead of guessing: `blood guide list`, `blood map --sig 'std.sys.Fs*'`, `blood show --docs NAME`.
- Text that comes from a drive or a file name goes through `drives.readable` before it is shown. Keep the raw value for matching.
- Error messages are for the person using the app: plain, short, and they say what to do next.
