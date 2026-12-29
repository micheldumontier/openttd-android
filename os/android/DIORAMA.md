# Diorama 0.1.0-alpha.2 for Android

Diorama is an experimental 3D fork of OpenTTD based on leechuck/openttd-android. This release targets 64-bit ARM devices with Android 9 or newer and OpenGL ES 3.0. It uses the app ID `io.github.micheldumontier.diorama` and its own signing certificate. The local development app uses a different ID and keeps separate app-folder saves.

## Update from the first public alpha

Install the APK over the previous public build and choose **Update**. Keep the existing app installed to preserve app-folder saves. Select **Resume** to return to your railway. The main menu may still display the previous source tag. Check Android app info for version 0.1.0-alpha.2.

## Try Heritage Junction

1. Download **Diorama-0.1-alpha.2-arm64.apk** from the GitHub prerelease. Open it in Downloads and install **Diorama Alpha**.
2. Choose **Keep in app folder**. No all-files access is required. Read the touch tips and choose your survey preference.
3. Tap **Play demo** to open Heritage Junction. The bundled copy stays separate from your own saves.
4. Choose **Menu → Game → Quit Diorama → Save and quit**. On your next launch, **Resume** opens your latest manual save.

To import another save, long-press the app icon and choose **App settings → Import saved game**. Select a .sav file in Downloads. The importer refuses to replace an existing filename.

App-folder saves are removed on uninstall. Export your progress before uninstalling. To take a game back to the Mac or the other Samsung device, use **Menu → Game → Quit Diorama → Save and quit**, then long-press the app icon and choose **App settings → Export latest save**. Export picks the most recently modified .sav in the main save folder. Use a new filename if your destination already contains a copy.

## Play

- Under **Menu → Scenery**, choose a season, time of day and weather independently. **Automatic** follows the calendar, lighting cycle or passing weather for that row. Manual choices work while paused and persist across sessions. Clear skies can still show winter snow on the ground.

- Drag one finger to pan. Pinch to zoom. Twist to rotate. Slide two fingers vertically to tilt. Use Back to close a panel or put away a tool.
- Tap Track and draw on the map with a finger or stylus. Review the price and choose Build or Cancel.
- Swipe the menu sidebar or the settings list independently. Bluetooth keyboard bindings are under **Menu → Controls**.
- **Menu → Camera** has Balanced and High quality. Balanced shortens the full-detail range and skips the lens pass. High adds reflections, ambient occlusion and depth of field. Shadow resolution updates when the renderer starts. Try Balanced on the Tab S6 and High on the Fold6. Switch to Balanced if the device gets hot or slows down.
- The Fold cover layout places camera controls on a second row. For construction, the unfolded display or landscape orientation gives more space.

## Optional USB sync

With USB debugging enabled and the Mac authorized, use Python 3 and Android platform tools. Close the game after saving. Run these commands from the folder containing the script.

```sh
python3 heritage_sync.py status
python3 heritage_sync.py push
python3 heritage_sync.py pull
```

Push copies the latest timestamped Heritage Junction save from the Mac to Android. Pull goes the other way. The script compares timestamps in filenames, refuses to replace different content at the same name and does not merge divergent games. Check both device clocks before switching devices. Use `--serial` to select one of several connected devices. The script defaults to ~/Documents/OpenTTD/save and the local development app. For the public alpha append `--device /sdcard/Android/data/io.github.micheldumontier.diorama/files/openttd/save` to each command. Use `--mac` for another local save directory and `--device` for another Android save directory. Transfers are manual. There is no cloud service.

## Testing and limitations

The first alpha was tested with a fresh install, Play demo, Save and quit and Resume. The second alpha was installed over it on an Android 15 ARM64 emulator. Checks covered Resume, changing scenery while paused, persistence after restarting and restoring Automatic. The development build was tested on an unfolded Galaxy Z Fold6, including full-screen mode and the Track panel. The game has a desktop heritage and some panels can feel cramped on small screens. The in-game version text reflects the development branch. Use the Android app version when reporting problems. Performance and audio quality vary by device.

## Build the alpha

Follow the [Android build instructions](README.md#building). The build used JDK 21, NDK 29.0.14206865 and vcpkg at f3e10653cc27d62a37a3763cd84b38bca07c6075. Configure your own signing key as described there. In os/android run

```sh
./gradlew :app:assembleRelease -Popenttd.applicationId=io.github.micheldumontier.diorama -Popenttd.appName="Diorama Alpha" -Popenttd.versionName=0.1.0-alpha.2 -Popenttd.versionCode=10002
```

See [COPYING.md](../../COPYING.md), [credits](../../CREDITS.md) and [third-party notices](opponents/openttd/THIRD_PARTY_LICENSES.txt). The APK includes the game data, computer opponents, and the demonstration save under os/android/demo.
