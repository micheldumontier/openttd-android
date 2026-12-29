# OpenTTD 3D on Apple Silicon

Launch OpenTTD Diorama on macOS and choose **Resume** to load the most recently modified manual save in your save folder or its subfolders. Resume skips Archive and autosave folders. **Load game** lets you select a different file. Search settings for "Show the map in 3D" to switch views. Hardware acceleration must be enabled.

This local fork uses the desktop Cocoa interface. It prepares the scene under the game lock in the Core Animation layer's drawing context. The shaders use GLSL 150 on macOS and GLSL ES 300 on Android. A 32-bit pixel buffer is required for transparent viewport compositing.

## Rebuild locally

Run from the root with Apple command line tools, Homebrew CMake, Ninja, pkgconf, libpng, lzo and xz. The app below is for local testing. Quit the old app before installing a replacement.

```sh
set -e
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_PREFIX_PATH=/opt/homebrew/opt/icu4c
cmake --build build --target openttd openttd_test -j 16
build/openttd_test
curl -fsSL https://github.com/OpenTTD/OpenGFX2/releases/download/0.9/OpenGFX2_Classic-20261202-main-ge51dbe9556.tar -o build/graphics.part
echo '3d48ab3b2eff49beaff7ace93f42714d20cbb9c4d087745488ae23ffce6e6c2c  build/graphics.part' | shasum -a 256 -c -
mv build/graphics.part build/baseset/OpenGFX2_Classic.tar
app="$PWD/build/OpenTTD 3D.app"
cmake --install build --prefix "$app/Contents/Resources" >build/install.log
sed -e 's/#CPACK_PACKAGE_VERSION#/16.0.1/g' -e 's/org.openttd.openttd/local.openttd.mac3d/g' -e 's/>OpenTTD</>OpenTTD 3D</g' -e 's/10.13.0/26.0/g' build/Info.plist.in >"$app/Contents/Info.plist"
cp os/macosx/openttd.icns "$app/Contents/Resources/OpenTTD.icns"
for dylib in "$app"/Contents/Frameworks/*.dylib; do codesign --force --sign - "$dylib"; done
codesign --force --sign - "$app"
codesign --verify --deep --strict "$app"

open "$app"
```

## Diorama camera controls

Open **Menu → Controls** and select the key beside an action. Press a letter, digit, arrow or Space to assign it. Escape cancels. Selecting an assigned key swaps the bindings. Shift is reserved for **Move faster**, so choose an unused key when replacing Shift. **Restore default keys** restores all ten bindings and enables movement.

| Action | Default |
| --- | --- |
| Move forward and backward | W and S |
| Move left and right | A and D |
| Rotate left and right | Q and E |
| Tilt toward the horizon and ground | R and F |
| Move faster | Hold Shift |
| Pause or resume | Space |

Middle-drag to rotate and tilt, right-drag to pan, Shift + right-drag to rotate horizontally, and scroll to zoom. **Menu → Camera** offers a vertical field of view of 20°–75° or Automatic. Face north resets the orientation and tilt. Pick a window preset or drag an edge or corner. Diorama remembers the windowed content size in macOS points, even across displays with different pixel densities.

The Mac stores camera keys, movement preference, field of view and scenery switches separately from saved games. The muted launcher can use a temporary configuration without resetting these preferences.

The strip between the clock and company funds controls the main 3D view.

- **Follow** tracks the nearest of your trains outside a depot.
- **Trackside** travels beside the train at a lower angle. Press the active Follow or Trackside button again to switch sides if scenery blocks the view.
- **Next** cycles through your trains. From Free or Flyover it starts tracking.
- **Flyover** orbits the current map position and varies the distance and elevation.
- **Free** leaves the camera at the current location. Panning, rotating, zooming and selecting a construction tool also end the shot.

## Diorama management

Use the left-hand controls in a company game. Open **Menu** and use the minus and plus buttons beside **Text** to adjust Diorama text and 3D map labels from 75% to 125% in five-point steps. The default is 90%. The Mac remembers the setting. Escape or a click outside the panel closes it. The simulation continues while the panel is open. Select Pause under Game if needed. Command-Shift-D switches between Diorama and Classic.

- **Dispatch** lists your trains and stations, company accounts and infrastructure, towns and industries. Select a list on the left and search by name. Choose **Route** on a train to reorder, append or remove stops. Choose **Orders** for cargo handling, non-stop running, platform position, a depot visit or a conditional jump. Switch between **Route**, **Orders**, **Timetable** and **Copy & share** without losing the selected stop. Choose **Timetable** to fine-tune travel and waiting times by one or ten ticks, set speed limits or learn times on the next circuit. **Copy or share orders** asks for confirmation before replacing the current route. Editing shared orders affects all linked trains.
- In **Depot**, choose an engine and wagons in **Train setup**. Select **Route & cost** to pick two stations and review the purchase. Check the physical connection, platform lengths and cargo before confirming the estimated price. Select a depot on the map to start there. **Manage stock** detaches wagons and attaches them to stopped trains in that depot.
- **Atlas** shows regional tracks and vehicles. Switch to **Services** to see links between scheduled stops. A link does not guarantee a usable track connection. The cargo and production layers scale markers by station backlog and last month's output. Click the map to move the camera.
- **Menu** opens Game, Controls, Camera, Sound, Scenery and the settings categories. Use **Load game** to search files and folders by name. Select a file title to see its details. **Save new copy** writes a timestamped save to the current save folder. **Load** asks for a second click before replacing unsaved progress. **Save as** accepts a new filename. Select the name of a saved game for its date, map dimensions, company count and NewGRF count. From there you can rename the save or move it into an Archive subfolder. Open Archive in the file list to play it again. Existing files are protected from name collisions. Open **Sound** for effects and music volume, mute buttons and individual game sounds. Under **Menu → Scenery**, choose a season, time of day and weather independently. **Automatic** follows the calendar, lighting cycle or passing weather for that row. Manual choices work while paused and persist across sessions. Clear skies can still show winter snow on the ground. Depth of field and track highlighting are on the same panel.

- Under **Menu → Game**, choose **Main menu** to leave the map or **Quit Diorama** to close the app. **Save and quit** and **Save and return to main menu** keep the loaded save name and replace its timestamp with the current date and time in a new copy. If saving fails, the game stays open. **Keep playing** or Escape cancels. The separate option to leave without saving discards unsaved changes.
- Settings categories appear directly below **Scenery**. Drag the gold scrollbar, click the track or scroll over the sidebar to reach more categories. Select a category to see its settings. Scroll over the right pane to move through a longer list without moving the sidebar. You can also drag the teal scrollbar or click its track. This works in Dispatch, depot stock, train routes, file browsing and detail lists too. Click a row for help, the default and direct numeric entry where available. Locked settings respect game and network permissions.
- **New game** on the welcome screen lets you select a climate, map dimensions and year. **Full generator** opens detailed landscape controls, AI settings and game scripts. **Use heightmap** browses PNG and BMP files, then opens the generator with rotation and elevation controls.

The construction toolbar highlights the selected tool. The strip above it shows the current cost or placement problem. **Done** ends placement.

## Specialist windows

The welcome screen provides **NewGRFs**, **Multiplayer**, **Online content**, **High scores** and **Help**. To change graphics, audio, language or autosave frequency, open **Options → System options**. Inside a company game, use **Menu → Game → NewGRFs** to inspect the current configuration. Editing is available only when allowed by OpenTTD.

Specialist windows use Diorama controls over the original OpenTTD window layouts. Sorting, dependencies, text editing, drag handles, game settings and network permissions remain with their original handlers. Select Classic in a company game to restore the original appearance.
