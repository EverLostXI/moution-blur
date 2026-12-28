# MouseBlur

MouseBlur adds soft motion blur along the path of your cursor. When you stop moving, the cursor becomes sharp again.

[Download the latest release](https://github.com/EverLostXI/moution-blur/releases/latest) · [View build status](https://github.com/EverLostXI/moution-blur/actions)

## Windows x64

The experimental Windows build runs on Windows 10 version 1703 or later and Windows 11. Download **MouseBlur.exe** from the latest release and run it. The executable is unsigned, so Windows may display a security warning. To verify the download, run `Get-FileHash .\MouseBlur.exe` in PowerShell and compare the result with the entry in `SHA256SUMS.txt` from the same release.

| Action | Result |
| --- | --- |
| Click the tray icon, launch the app again, or press Ctrl+Alt+B | Pause or resume the effect |
| Right-click the tray icon | Choose a shutter angle or quit |
| Run `.\MouseBlur.exe --quit` from the app directory | Ask the running instance to quit |

If another app uses the keyboard shortcut, use the tray icon. Avoid running MouseBlur alongside Windows Magnifier or other cursor replacement tools.

MouseBlur listens for movement through Raw Input and draws the cursor at its desktop coordinates in a click-through layered window. It uses the Windows Magnification API to hide the system cursor only during motion. A second MouseBlur process restores the cursor if the main process exits or stops responding.

### Build from source

Install Visual Studio 2022 with the **Desktop development with C++** workload and the Windows SDK. Open an x64 Developer Command Prompt in the repository's `MouseBlur` directory and run the following commands.

```bat
windows\build.cmd
start /wait MouseBlur.exe --test
echo %ERRORLEVEL%
```

An exit code of `0` means the test passed. It checks the blur algorithm, cursor image conversion, layered window, and watchdog startup without hiding the system cursor.

## Linux X11

MouseBlur supports Cinnamon on X11 with desktop compositing enabled. Native Wayland sessions are unsupported.

On Linux Mint or Ubuntu, open a terminal in the `MouseBlur` directory from the extracted Linux source archive or the cloned repository and run the following commands.

```sh
sudo apt install build-essential libx11-dev libxfixes-dev libxi-dev python3-gi python3-cairo gir1.2-gtk-3.0 gir1.2-xapp-1.0
./build
./MouseBlur
```

Run `./launcher` to create `MouseBlur.desktop` in the current directory. Run it again if you move the folder. Minimize the window to keep MouseBlur running. Close it or quit from the tray to restore the system cursor.

### Command-line controls

```sh
./MouseBlur --toggle
./MouseBlur --on
./MouseBlur --off
./MouseBlur --status
./MouseBlur --quit
```

The Linux renderer redraws the cursor on XInput2 motion events and uses XFixes to hide the system cursor temporarily. The control app monitors the renderer's heartbeat. When the renderer disconnects from X11, the X server releases its request to hide the cursor.

## Shutter angle and limitations

Both platforms share a C renderer that combines color and opacity across 64 samples of the cursor path during each exposure.

- Choose a smaller shutter angle for a sharper cursor or a larger angle for softer motion. The default 180° setting exposes half a frame, about 8.3 ms at 60 Hz. Linux uses a fixed 60.05 Hz reference. Windows uses the primary display's reported refresh rate.
- Desktop compositing can add visual latency. Exclusive fullscreen apps, pointer locking, animated cursors, and monitors with different refresh rates can affect the overlay. MouseBlur skips cursors larger than 96 × 96 pixels.
- MouseBlur leaves your cursor theme and startup settings unchanged. To uninstall it, quit the app and delete its directory.

## Publishing a release

Every push to `main` triggers builds and self-tests on Linux and Windows. To publish a release, update [RELEASE.md](RELEASE.md), commit the changes, and push a new version tag such as `v1.0.1`. Once both checks pass, GitHub Actions publishes the Windows executable, Linux source archive, and SHA-256 checksums.
