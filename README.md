# Ipe Library

Ipe Library helps you find and reuse drawings without hunting through folders
or reopening files one by one. It turns your Ipe drawing folders into a
searchable, previewable library: choose a drawing and page, then drag its
editable objects into Ipe or copy them and paste in Ipe. Move the mouse and
click to place them; your source drawings remain unchanged. This is a separate
window, not a docked Ipe panel.

## Requirements

- Windows x64, Visual Studio 2022 C++ tools, and CMake 3.21 or newer.
- Qt 6.12.1 for MSVC 64-bit, including Widgets, Xml, and Concurrent.
- Ipe 7.3.2 or a compatible version to use the bridge and preview renderer.

## Quick start

1. Build the application. Set `QT_DIR` to your Qt MSVC x64 directory:

   ```powershell
   $env:QT_DIR = 'C:\Qt\6.12.1\msvc2022_64'
   .\build-cpp.ps1
   ```

   The build script creates `build\cpp\Release\IpeLibrary.exe` and deploys
   Qt runtime DLLs and plugins under `resources`. Keep that folder beside the
   launcher and its `ipe-library.ini`. Building still requires the Qt
   development package. Ipe and the Microsoft Visual C++ Redistributable are
   not bundled.

2. Start the library window with a folder of drawings:

   ```powershell
   & '.\build\cpp\Release\IpeLibrary.exe' 'D:\path\to\drawings'
   ```

   Choose **Configure IPE installation folder** when prompted, and select your
   Ipe installation or its `bin` folder. The app saves your choice in
   `ipe-library.ini` beside the launcher and installs the bundled Lua bridge
   into the selected Ipe installation. Restart Ipe afterward. You can change
   the installation later from **IPE installation** in the top bar.
   If saving fails, the setting works for this session only.
   Extract the application to a writable folder to save it.
   Cancel to keep browsing `.ipe` and `.xml` files without previews or PDF
   listings.

3. Use **Open IPE** to launch Ipe. Select a drawing and page in the library
   window. Drag it onto Ipe's canvas,
   or choose **Copy to IPE** and press Ctrl+V in Ipe. Move the mouse and click
   to place it, or press Escape to cancel. You can also add library folders from
   the app's **File** menu.

At startup, `IPE_BIN_DIR` takes precedence over the saved setting. If it points
to the wrong folder, correct or unset it before restarting. The app also checks
`PATH` for `iperender.exe`; opening drawings in Ipe requires `ipe.exe`, and
Ipe PDF support requires `ipetoipe.exe` beside the renderer.

The bridge uses internal Ipe image-drop and paste callbacks that are not
documented extension points, so they may change between Ipe versions. The
cross-application drag gesture has not yet been verified on a clean PC.

## License

This project is licensed under GNU General Public License version 3 only.
See [`LICENSE.txt`](LICENSE.txt). Qt and Ipe are separate dependencies with
their own license terms.
