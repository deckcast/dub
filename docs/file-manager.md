# File manager menus

Dub can add the items **Checksums** and **Convert** to the right-click menu of your file manager. Select files or folders, right-click, and select an item. The item opens the Dub window with the selected files and folders:

| Item | Page |
| --- | --- |
| Checksums | **Explore › Checksums**. When all the selected files are checksum files, the page checks them at once. Else, select the kinds and click **Write checksum files**. See [window.md](window.md#checksums) |
| Convert | **Convert › Disc image** for one disc image (`.cue`, `.ccd`, `.mds`, `.nrg`, `.cdi`, `.iso`, `.toast`, `.cdr`, `.dmg` or `.img`). Else, **Convert › Audio files** with the files and folders |

The items are for your user only. They need no administrator rights. Dub writes only its own files and registry keys.

## Add and remove the items

Do one of these steps:

- In the window, click **Tools › File manager menus...**, then click **Add menus** or **Remove menus**.
- In a terminal, type `deckcast-dub-cli menus install` or `deckcast-dub-cli menus remove`. `deckcast-dub-cli menus` shows the items that are installed.

The items start the window program `deckcast-dub` in the folder of the program that adds them. To use another program, type `deckcast-dub-cli menus install --program PATH`.

If you move Dub to another folder, add the items again.

## Windows Explorer

Dub writes registry keys in `HKEY_CURRENT_USER\Software\Classes`, for all files (`*`), for folders (`Directory`) and for the background of a folder (`Directory\Background`). Each key is the submenu **DeckCast Dub** (`shell\DeckCastDub`) with one sub-item for each item.

On Windows 11, the items are in **Show more options**.

Explorer starts one Dub process for each selected file. Thus the command of each item is `deckcast-dub --gather ID "%1"`. The first process collects the files of the other processes for 0.4 seconds, then opens one window with all the files. The other processes stop at once. The processes use the folder `deckcast-dub-gather` in the temporary folder.

## macOS Finder

Dub writes one Quick Action for each item in `~/Library/Services`: **Checksums with DeckCast Dub.workflow** and **Convert with DeckCast Dub.workflow**. The Finder shows them in **Quick Actions** and in **Services**. Each Quick Action runs a shell script. For Dub in an app bundle, the script opens the app with `open -n -a`.

If the Finder does not show an item, open **System Settings › Keyboard › Keyboard Shortcuts › Services**, and make sure that the item is on.

## Linux and BSD

Dub writes the items for each file manager that it finds: the program is on the `PATH`, or its folder is there.

| File manager | Files | Menu |
| --- | --- | --- |
| GNOME Files (Nautilus) | `$XDG_DATA_HOME/nautilus/scripts/DeckCast Dub/Checksums` and `.../Convert` | **Scripts › DeckCast Dub** |
| Caja (MATE) | `$XDG_CONFIG_HOME/caja/scripts/DeckCast Dub/Checksums` and `.../Convert` | **Scripts › DeckCast Dub** |
| Nemo (Cinnamon) | `$XDG_DATA_HOME/nemo/actions/deckcast-dub-checksums.nemo_action` and `deckcast-dub-convert.nemo_action` | **Checksums with DeckCast Dub** and **Convert with DeckCast Dub** |
| Dolphin (KDE) | `$XDG_DATA_HOME/kio/servicemenus/deckcast-dub-menu.desktop`, and for Dolphin 5 the same file in `$XDG_DATA_HOME/kservices5/ServiceMenus` when that folder is there | **DeckCast Dub** |
| Thunar (Xfce) | Two actions in `$XDG_CONFIG_HOME/Thunar/uca.xml`. The other actions in the file stay | **DeckCast Dub** |

`$XDG_DATA_HOME` is `~/.local/share` and `$XDG_CONFIG_HOME` is `~/.config` when the variables are not set.

The scripts and the Dolphin file are executable, because the file managers need that. Thunar reads `uca.xml` when it starts. To see the new items, type `thunar -q` and open Thunar again.

## Code

The module `deckcast/dub/file_manager_menus.hpp` of the engine makes the files and the registry values. The tests (`file_manager_menus_test.cpp`) check the text of each file, the quotes of program paths with spaces, quotes and `$`, the Thunar file with other actions, the registry values, an install and a removal in a test home folder, and the collection of the files of five processes. On macOS, the tests check the property lists with `plutil -lint`. A test with each real file manager is still open.
