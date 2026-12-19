# Forensic mode: details

The overview is in [forensic-mode.md](forensic-mode.md). The mount block of each system is described in DeckCast core, `docs/modules/fs-mount-block.md`.

## Design

- `DiscSource::set_forensic_mode()` locks the writes first, then starts the mount block (`block_mounts()`). When the mode stops, it stops the mount block first, then unlocks the writes. Thus no write can come between the two.
- `DiscSource::open_usb()`, `write_usb()` and `check_usb_volume()` are not virtual. They refuse a write in forensic mode with `unsupported`, then call `do_open_usb()`, `do_write_usb()` or `do_check_usb_volume()` of the subclass. Thus each source (the drives of the system and the demo) gets the same check.
- Explore › Files and Partitions also refuse to open a disk image file for writes, because an image file can be evidence too.
- `MainWindow::set_forensic_mode()` runs on its own thread, because pkexec waits for the password and diskpart takes some seconds. The result comes back on the UI thread.

## Settings

| Key | Value |
| --- | --- |
| `forensic_mode` | The mode is on. Dub turns it on again at the start. |
| `mount_block_restore` | The restore data of the active mount block. Dub writes the settings file at once when the mode changes. |

When Dub closes, it stops the mount block and clears `mount_block_restore`, but keeps `forensic_mode`. If Dub crashes, `mount_block_restore` stays. At the next start, Dub puts back the system settings with it first.

On Windows, a disk that was connected during forensic mode can stay offline after the mode stops. Put it online in Disk Management.

## On the command line

```
deckcast-dub-cli forensic-mode on
deckcast-dub-cli forensic-mode status
deckcast-dub-cli forensic-mode off
```

- Windows and Linux: `on` starts the mount block and writes the restore data to `forensic-mode.txt` in the settings folder of Dub. The block stays after the program ends. `off` puts back the settings and removes the file. On Linux, a restart of the computer also removes the udev rule.
- macOS: `on` keeps the block until you press Enter, because the system removes it when the program ends.
- The command-line program writes only when you give a write command (`volume`, `wipe`, `partition`, `usb`). The file does not lock these commands.

## Tests

- `MainWindow.TurnsForensicModeOnAndOff`: the menu check mark, the settings file, the refused writes, and the mode at the next start.
- `MainWindow.RestoresTheMountSettingsAfterACrash`: restore data at the start.
- `ExploreFilesPage.WritesNothingInForensicMode`: Change and Secure erase are disabled.
- `Options.ForensicMode`: the command-line actions.
