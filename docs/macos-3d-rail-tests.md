# Mac 3D railway gameplay checks

The installed Apple Silicon build was checked with the 3D main viewport active. The local test programs use the game's construction commands, train purchase and order system, simulation and Cocoa renderer. They run in separate processes with seed 42. The installed app was also checked visually after loading the two-train save.

## Results

| Scenario | Observations |
| --- | --- |
| Four-way junction | The middle tile contains two through tracks and all four curves. A train with two passenger coaches served A, B, C, D and returned to A. It traversed the junction straight and on turns. |
| Signals | Five two-way electric block signals protected the approaches and line. At each of four changes on the monitored direction, the generated red and green lamp geometry matched both signal states. The perpendicular layout also used a path signal before the tunnel. |
| Bridge | A five-tile wooden rail bridge carried the train at deck height. The engine spent 392 simulation ticks on the elevated span across the two traversals. |
| Tunnel | Both portals connected through a raised ridge. The engine was hidden for 247 simulation ticks inside the tunnel and reached stations beyond both portals. |
| Crossing traffic | Two trains on perpendicular routes reached five and eight scheduled stops respectively. Neither crashed and the leading engines never shared the intersection tile. No sustained stop at a red light was measured. |
| Selection | Before the fix, 14 of 72 projected bridge deck centres selected a different tile. After the fix, all 72 passed on each orientation, with eight camera headings, three distances and three interior deck tiles. |
| Regression suite | 126 cases passed with 206,607 assertions. |

The tests exercise one junction layout in two orientations and one bridge type. They do not measure profitability, every signal variant, or long-term congestion. The construction steps used commands, not manual mouse drags.

## Replay

Open **Load Game → 3D Junction Demo**. Watch one train cross the bridge and disappear into the hill while the other serves the perpendicular line. Use the zoom buttons for a close view of the signal lamps. The demo has no instrumented code.

The local build directory contains the test drivers and logs. The files named advanced, rotated and cross each have a Python build script, a C++ include and a log. The drivers link a test-only game loop with the normal build objects. The installed executable uses the normal game loop.
