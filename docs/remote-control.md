# Remote control ("virtual controller")

`BLACKKAT_REMOTE=<dir>` lets a test driver steer the running game step by step: press keys, wait, take a screenshot of the game picture, read or write game memory, and decide the next step from what came back. A fixed key script (`BLACKKAT_KEYSCRIPT`) cannot react to the screen; this can.

blackkat reads command lines appended to `<dir>/in.txt` and appends one answer line per command to `<dir>/out.txt`: `<line number> ok ...` or `<line number> error ...`. Commands run in order.

| Command | What it does |
| --- | --- |
| `down <key>...` / `up <key>...` | Press / release keys. Key names as in `BLACKKAT_KEYSCRIPT` (`x z c v enter tab up down left right w a s d q e lshift rshift i j k l space f6 f8 f9 rctrl`). |
| `tap <key>[+<key>...] [ms]` | Press, hold (150 ms unless given), release. |
| `wait <ms>` | Do nothing for a while; held keys stay held. |
| `shot <file.png>` | Save the game picture as shown now, into `<dir>`. |
| `peek <hex address> <u8\|u16\|u32\|s32\|f32\|str> [count]` | Read game memory. |
| `poke <hex address> <u8\|u16\|u32\|s32\|f32> <value>` | Write game memory. |
| `vsync` | The emulated vertical-blank counter. |
| `pad [button...]` | Hold exactly these pad buttons on a virtual controller in port 1 (none: release all). Names: `cross circle square triangle l1 r1 l2 r2 l3 r3 start select up down left right`. Does not depend on the keyboard bindings. |
| `press <button>[+<button>...] [ms]` | Hold the buttons for a while (150 ms unless given), on top of what `pad` holds. |
| `stick <lx> <ly> [<rx> <ry>]` | Both analog sticks, -1 to 1 (x right, y down). `stick off` gives the sticks back to the keyboard and controllers. |
| `state` | One line: island id, ship position, camera eye and target, game clock, frame timing, health, vertical-blank counter. |
| `waitfor <hex address> <type> <==\|!=\|<\|>> <value> [timeout ms]` | Wait until game memory meets the condition (10 s unless given). |
| `sail <x> <z> [radius] [timeout ms]` | At sea: set sail and steer the ship to a point in the coordinates `state` reports. Answers `ok` within the radius (15 unless given), else `error timeout`, `error stuck` (no movement for 6 s) or `error no ship`, each with the distance left. |
| `quit` | Close the game. |

The keys take the same path as real key presses, so the keyboard bindings decide which pad input they are. With the default bindings: arrows or WASD = D-pad, `x` Cross, `c` Circle, `z` Square, `v` Triangle, `q` L1, `e` R1, `lshift` L2, `rshift` R2, `enter` Start, `tab` Select, `i k j l` right stick.

With no command for `BLACKKAT_REMOTE_IDLE` seconds (default 60) the game closes itself, so a driver that stops never leaves a game running.

The virtual controller is `ps2x_pad_virtual` in the runtime (`ps2_pad.cpp`): its buttons are merged with the keyboard and controllers, its sticks replace theirs while on.

`sail` takes the ship's heading from its own movement and holds pad left or right until the bearing to the target is within about 6 degrees. Tested in the first sailing mission: three legs in a row, including one back the way it came, each reached within the 12-unit radius in 11 to 12 seconds.

Not there: a helper for walking on land (the camera target that `state` reports follows the player, so a driver can steer with `stick` and read that), and anything that knows about obstacles: `sail` goes in a straight line.

Tested: a hidden game was driven from the title screen into the first sailing mission; three sea-chart flags were set with `poke`; the ship was sailed for 36 seconds with a held key and screenshots in between; L2 dismissed the mission banner; `quit` closed the game. Not done yet: steering the ship into open water and using the sea chart.
