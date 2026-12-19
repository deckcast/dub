# Forensic mode

Forensic mode keeps the data of an evidence drive as it is. When it is on:

- Dub does not write to USB drives, memory cards or disk image files. Explore › Files **Change** and **Secure erase**, Partitions **Apply**, Burn › USB drive and chkdsk are disabled or refused.
- The system does not mount the USB drives and memory cards that you connect. The system cannot write to them (for example the last mount time or a journal).
- Dub can read the drives: Explore › Files, the partition report, the MBR viewer and the forensic images work.

Click **Tools › Forensic mode** to turn it on or off. While it is on, the header shows **Forensic mode**. Dub keeps the setting and turns the mode on again at the next start. The command-line program has `forensic-mode on|off|status`.

| System | How the system stops the mounts | Rights |
| --- | --- | --- |
| Windows | SAN policy "Offline All", no automatic mounting, and write protection of USB storage | Administrator: click Yes in the UAC prompt when Dub starts |
| Linux | A udev rule that tells udisks to ignore USB drives and memory cards | pkexec asks for your password |
| macOS | Disk Arbitration refuses the mounts of external disks while Dub runs | None |

Do these steps in this order:

1. Remove the evidence drive.
2. Turn on forensic mode.
3. Connect the drive.

A drive that is mounted when forensic mode starts stays mounted. If the mount block cannot start (for example, no administrator rights), Dub still writes nothing, and a notice tells you that the system can mount drives.

Forensic mode is not a hardware write blocker. Use a hardware write blocker when the law or your procedure tells you to.

The details are in [forensic-mode-details.md](forensic-mode-details.md).
