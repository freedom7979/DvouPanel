# DvouPanel 0.9.11

[Český návod](README-cz.md) · [Downloads](https://github.com/freedom7979/DvouPanel/releases/latest) · [Screenshots](screenshots)

DvouPanel is a dual-pane file manager for Windows 10 version 1703 or later and Windows 11 on x64. An experimental native ARM64 build is available for Windows on Arm. Both panes use the Windows Shell file view, with independent tabs and keyboard shortcuts for working between panes. The first run opens Documents on the left and Downloads on the right. A highlighted frame identifies the active pane.

## Installing and running

- **Install for this user.** Download and run `DvouPanel-Setup-0.9.11.exe` for x64 or `DvouPanel-Setup-0.9.11-arm64.exe` for ARM64. Runtime testing on Windows ARM64 is pending. The default folder is `%LOCALAPPDATA%\Programs\DvouPanel`. Open **DvouPanel** from the Start menu afterward. You can uninstall it from **Settings → Apps → Installed apps**. Installing a newer version in the same folder preserves the settings file and its location.
- **Run without installing.** Extract `DvouPanel-0.9.11.zip` (x64) or `DvouPanel-0.9.11-arm64.zip` into a writable folder and run `DvouPanel.exe`. Keep `lang`, `README-en.md`, and `README-cz.md` alongside it for localization and F1 help.

## Locations and tabs

The **Locations…** list starts with **This PC**, followed by drives in letter order, available OneDrive sync roots, and phone locations that Windows exposes to File Explorer through CrossDevice. Favorites and pinned Quick Access folders share one group sorted by folder name. Other locations appear alphabetically at the end. **Alt+F1** opens the left list and **Alt+F2** opens the right list. With the list open, type part of a name to highlight a match, with or without accents, then press **Enter** to open it. **Backspace** shortens the search and **Esc** closes the list. Selecting a drive already open in the opposite pane opens the same folder. Selecting another drive opens its root. **Go → This PC** opens the drives overview in the active pane.

Each pane has its own tabs. Use **+** or **Ctrl+T** to add a tab at the current folder. Drag a tab to reorder it. Middle-click or press **Ctrl+W** to close a tab while keeping at least one open in the pane. Each tab has its own navigation history.

In dark mode, tabs have top and side borders, and the selected tab is highlighted.

The current path appears directly below the tabs. Point at a folder name to underline it, then click a parent folder to open it. If the whole path does not fit, use **…** to see the hidden parts. Click the empty area, double-click the path, or press **Ctrl+L** to edit it. Press Enter to open the path or Esc to leave editing. Middle-click a path segment to open it in a new tab in the opposite pane. When you confirm a pasted path, DvouPanel strips enclosing quotes, normalizes separators, and expands existing environment variables such as `%USERNAME%` or `[USERNAME]`.

**Ctrl+Shift+O** opens the selected folder in the opposite pane. If a single folder is not selected, it opens the current folder.

The down arrow under **+** opens the recent folders list in either pane. Select a folder to open it in that pane. **Go → Recent folders…** opens the list for the active pane. DvouPanel keeps the last 20 folders by default. In **Settings → Settings… → Recent folders to keep**, enter a number from 0 to 100. Enter **0** to clear the list and stop recording visited folders.

Click **\\** to open the drive or share root. Click **..** or press **Backspace** in the file list to go up one level.

## Windows Registry

Choose **Registry** in **Locations…** in either pane. Open one of the Windows hives and browse its keys. The list shows subkeys and the names, types and data of values. You can also enter a path such as `registry:\HKEY_CURRENT_USER\Software` using **Ctrl+L**. Registry locations are restored with the other tabs. In the panes and search results, keys have folder icons and values have icons based on their data type.

- **Ctrl+S** filters key and value names in the current key. Enter part of a name or a wildcard such as `*settings*`. **Esc** clears the filter.
- **Alt+F7** opens Registry search at the current key when the active pane shows the Registry. Search key names, value names, or value data recursively. Choose **Go to key** to open a result. **Tools → Find in the Registry…** is available from the file view as well. Value data search reads up to 1 MiB per value.
- Use **File → New registry key…** (**F7**) to create a subkey. **F2** renames the selected key, **Shift+F4** adds a value, and **F4** edits a supported value.
- **Del** or **F8** permanently deletes the selected item after confirmation. Deleting a key also deletes its subkeys and values. The app uses your current Windows permissions and protects the hive roots from renaming or deletion.
- **File → Export registry selection…** saves the selected key, including its values and subkeys, or only the selected value to a `.reg` file.

## Shortcuts

| Shortcut | Action |
|---|---|
| F1 | Open this guide in the Markdown viewer. |
| Tab in the file list | Switch panes. |
| Alt+F1 / Alt+F2 | Open the left or right Locations list. |
| Ctrl+T / Ctrl+W | Add or close a tab in the active pane. |
| Ctrl+Tab / Ctrl+Shift+Tab | Switch to the next or previous tab. |
| Ctrl+L | Select the current path. Type a folder path and press Enter. Press Esc to restore the previous path. |
| Ctrl+Shift+O | Open the selected or current folder in the other pane. |
| Backspace / Alt+Up | Open the parent folder. |
| Alt+Left / Alt+Right | Go back or forward in the current tab's history. |
| Ctrl+R in the file list | Refresh the active pane. |
| Ctrl+S | Open the quick name filter. Enter returns to the list and Esc clears the filter. |
| Ctrl+E | Focus the command line. Press Enter to run a command. |
| Ctrl+Shift+Enter | Append the full path of a selected item to the command line. With no selection, append the current folder path. |
| Alt+F7 | Search the active folder or Registry key. |
| F3 | View the selected file. In the viewer, F3 opens Find and Enter finds the next match. |
| F4 | Edit the selected file. The default editor is `notepad.exe`. |
| Shift+F4 | Create an empty file and open it in the configured editor. The dialog offers the selected filename with its extension and highlights the part before the extension. |
| F5 / F6 | Copy or move the selected items to the other pane. |
| F7 | Create a folder. The dialog suggests the selected item's name and drops the extension for a file. |
| Del / F8 | Confirm moving the selected items to the Recycle Bin. |
| Shift+Del | Ask for confirmation before permanently deleting the selected items. **OK** has focus. |
| Alt+Enter | Show Windows properties for the selection. |
| Alt+F4 | Exit DvouPanel. |
| Right-click a file or folder | Open the Windows context menu. |

For **F5** and **F6**, open a filesystem folder in the destination pane and select the source items. The confirmation shows the source, destination, and item count. **OK** has focus, so Enter adds the transfer to the queue. Transfers run in order in the background, including extraction when copying files from an open ZIP archive. You can continue working in either pane and confirm additional transfers. The queue opens automatically when you add a transfer while another is active or waiting. You can also open **Tools → Transfer queue…** to see running and waiting transfers or remove waiting ones. Windows handles progress, cancellation of the active transfer, and name conflicts.

In the **F5** confirmation, **Overwrite older files only** copies missing files and replaces existing files only when the source has a later modification time. The destination file is kept when the timestamps match. Windows may still ask to confirm a folder merge.

The command line at the bottom runs commands in the active pane's folder. For example, `powershell` starts PowerShell at that location. For a network path, Windows Command Prompt temporarily maps a drive.

Press Up or Down in the command line to browse its history. Open the list with the arrow on the right, with **Alt+Down** in the command field, or via **Go → Command line history…**. Press Enter or double-click a command in the list to insert it. Press Enter in the command field to run it. Select a command and click **Remove from history** or press **Delete** in the list to remove that entry. Command history and recent folders are saved in the settings file.

## Selecting items

Use the **Select** menu to work with items in the active pane. To select a group, enter a pattern such as `*.txt;*.md`. An asterisk matches any number of characters and a question mark matches one character.

| Keypad shortcut | Action |
|---|---|
| Num+ / Num- | Select or deselect items matching a pattern. |
| Ctrl+Num+ / Ctrl+Num- | Select or deselect all visible items. |
| Num* | Invert the selection. |
| Alt+Num+ | Select files with the same extension as the focused file. |
| Num/ | Restore the saved selection for this folder and tab. |

**Remember selection** keeps the current selection in memory for the active folder and tab. You can also save a list of selected names to a text file and load it in the current folder. Four clipboard commands copy selected names or full paths, optionally with tab-separated details.

**Compare folders (Shift+F2)** selects files present on only one side and the newer versions of matching files. When the modification times match and the sizes differ, it selects both versions. **Select newer and hide identical files** also temporarily hides files with the same name, size, and modification time. Run the command again to show those files. The comparison covers files directly inside the two open folders.

## Search, compare, and synchronize

Open **Tools → Find…** and search for a full or partial filename or for text in files. Filename masks support `*` and `?`. Use `cs*.jpg` for JPG filenames beginning with `cs`, or `*cs*.jpg` to find `cs` anywhere in the filename. The **Extension** field narrows name or content searches, for example to `jpg; png`. Results also show the modification date and the extension. You can change the starting folder and continue using the main window while the search includes its subfolders. Use **Stop** to interrupt it. Content search supports UTF-8, UTF-16 with a byte order mark, and the system encoding, up to 16 MiB per file. **F3** previews a result and highlights the first match for a content search. **F4** uses your configured editor. **Go to file** opens the result's folder in the active pane and selects the file. Markdown files have a formatted preview and a source view.

**Compare file contents** opens two files side by side and highlights textual differences. You can select two files in one pane, select one in each pane, or let DvouPanel find a same-named counterpart in the other pane. The editors scroll together. Use **Previous difference** and **Next difference** to jump between changes. Turn on **Edit mode** to edit either file or copy the current line to the corresponding position on the other side. Save each changed side using its own Save button. Binary files and files beyond the text preview limit are compared byte by byte.

**Synchronize folders** displays both folder paths above the comparison list. **Subfolders**, **By content**, and **Ignore dates** are enabled initially. Press **Compare** after changing paths or options. The list shows names, sizes, and dates for both sides, with status and transfer direction in the middle. Filter the list to show left-only, right-only, matching, or different files. Double-click a different file to open the side-by-side comparison. Use the context menu or direction buttons to plan copies for the selection. With an empty selection, a direction button sets that direction on the eligible visible rows that have no plan. **Apply plan…** reviews all planned copies, including those hidden by a filter, and asks for confirmation before replacing files. Search and synchronization skip symbolic links and directory junctions when traversing folders.

## Folder views

**View** offers **Extra large icons**, **Large icons**, **Medium icons**, **Small icons**, **List**, **Details**, **Tiles**, and **Content** for the active pane. It remembers the selected view for that folder. On Windows 11, **View → Compact view (Windows)** and **View → Compact view** in File Explorer control the same Windows setting. Both panes use the modern file view at the selected spacing, and DvouPanel applies changes while it is running. On Windows 10, **Compact view** is a DvouPanel setting and switches both panes to the classic compact list. **View → Show hidden items** applies to both panes. Protected system files follow Windows File Explorer options.

**View → Quick name filter** (**Ctrl+S**) narrows the item list in the current folder. Enter part of a name or a wildcard such as `*.txt`. Enter returns focus to the list and Esc clears the filter. Each tab has its own filter, which clears when you navigate to another folder.

**View → SVG thumbnails…** opens a gallery for the active folder and displays up to 512 SVG files. Enable **Include subfolders** to scan subfolders. The gallery loads in the background and **F5** refreshes it. Double-click a thumbnail or use **Go to file** to select its file in the originating pane. The built-in renderer may omit embedded text and some advanced SVG elements. For SVG thumbnails directly in the Explorer file view, Windows can use an installed thumbnail extension. [Microsoft PowerToys File Explorer add-ons](https://learn.microsoft.com/en-us/windows/powertoys/file-explorer)

Use **Background** in the gallery to choose a white, dark, or checkerboard background for the thumbnails. White is the default. DvouPanel remembers your choice after restart.

**Saved DvouPanel views…** opens the editor for folder views stored in the `[FolderViews]` section of your settings file. You can add, change, or remove a rule by folder path. File Explorer stores its per-user views separately and uses folder templates such as Documents or Pictures when there is no saved view. When DvouPanel has no saved rule for a folder, it uses the view supplied by the Windows Shell. **Windows File Explorer Options…** opens the system settings. In File Explorer, use **View → Apply to Folders** in that dialog to update the default for folders of the current type. [Windows view state](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nf-shobjidl_core-iexplorerbrowser-setpropertybag) · [Folder types](https://learn.microsoft.com/en-us/windows/win32/shell/foldertypeid)

## Settings and languages

Use **Settings → Add current folder to favorites** to add the active folder to **Locations…**. Open **Settings → Settings…** to edit the list, choose the F4 editor or language, set the recent folders limit, or browse for a settings file. By default, `DvouPanel.ini` is next to the executable. Changing its location copies the current settings to the selected file and saves that path in `DvouPanel.settings-path` next to the executable.

Session restore remembers open tabs, their order, the active tab and pane, and the window placement. A fresh window starts at 1366 × 768 pixels at 100% display scaling. The controls and starting window size follow Windows display scaling, and the window fits the available work area.

In **Appearance**, choose **Follow Windows**, **Light**, or **Dark** for the color mode. You can follow the Windows accent color or pick your own independently. Automatic choices respond to Windows changes while the application is open. The accent marks the active pane's frame and path text. The other path uses the normal text color. High contrast uses the Windows contrast palette.

Menu icons and the toolbar are on by default. Change **Show menu icons** or **Show toolbar** independently in **Appearance**. An upgrade keeps any choices already saved.

Toolbar commands have captions below their icons. Turn off **Show toolbar captions** to display icons with captions on hover. The toolbar indicates whether toggle commands such as **Show hidden items** and **Compact view** are checked. Use **Customize toolbar…** to add, remove, reorder, or restore the default buttons. Confirm the settings dialog to save the layout. Use **More commands** to reach buttons that do not fit in the window.

Use **F3 and comparison font** to choose a shared font and point size for the built-in viewer and both panes of the file comparison. **Default** restores their original font settings.

In **Settings… → External tools…**, choose separate programs for file comparison and folder synchronization. Leave **Program** blank to use the built-in tool. DvouPanel passes the two full paths in left-to-right order. Optional arguments can include both `{left}` and `{right}`. If you omit the placeholders, DvouPanel appends both paths to the arguments.

For WinMerge, select `WinMergeU.exe`. Leave arguments blank for file comparison or add `/r` for recursive folder comparison. Use the WinMerge window to control transfers. If you edit files in the external comparison launched from built-in synchronization, click **Compare** to refresh the built-in results. [WinMerge command line](https://manual.winmerge.org/en/Command_line.html)

A language change takes effect on the next launch. Automatic mode uses Czech when the Windows user interface is Czech and English otherwise.

The interface source text is English. DvouPanel includes a Czech translation, and `lang/cs.lng` next to the executable can override individual Czech entries. For other languages, DvouPanel shows the English source text when a translation is missing.

To add a language, copy the `lang/en.lng` template to a new file such as `lang/de.lng`. Keep the file in UTF-8 and set the language's display name on the `@name` line. Leave the English keys before the tabs intact. Translate the values after the tabs and preserve escapes such as `\t` and `\n`. Choose the added language in **Settings…**.

If you have a custom translation for version 0.8.0, transfer the translated values from its second column to the new template. The first column now uses the English source text as keys.

You can optionally pass the startup folders as two arguments, left first.

```powershell
& 'C:\repo\DvouPanel\DvouPanel.exe' 'C:\repo' 'C:\Users\Public'
```

## Building from source

Run `.\build.ps1` from an x64 Visual Studio Developer PowerShell with C++ and Windows SDK tools. For LLVM-MinGW, add its `bin` directory to PATH or run `.\build.ps1 -ToolchainBin 'C:\tools\llvm-mingw\bin'`. The script builds `src` into `DvouPanel.exe`. Keep `lang` and the two README files alongside the executable for localization and F1 help.

To build the installer after building the application, run `ISCC.exe .\installer.iss` with Inno Setup. The installer is written to `build\installer`.

## Windows Shell integration

DvouPanel embeds `IExplorerBrowser` in each opened tab. Windows Shell supplies the file list, selection, and context menus. DvouPanel handles the window, tabs, path controls, and commands across panes. Copy and move use Windows `IFileOperation` with the selected shell items. [Explorer integration](https://learn.microsoft.com/en-us/windows/win32/shell/developing-with-windows-explorer) · [File operations](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nn-shobjidl_core-ifileoperation)
