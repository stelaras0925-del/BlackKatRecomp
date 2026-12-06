# Save states (F8 / F9)

In-game save states are a Black Kat runtime feature (magic `BKSS`, version 2). They are
separate from the game's own memory-card saves.

## Keys

- **F8** dumps a state to a new file named `dump_<vsync>.bkss` (the vsync tick is unique, so F8 will not overwrite a previous dump).
- **F9** loads a state.

`BLACKKAT_KEYSCRIPT` also accepts `f8` and `f9` (for example `20000:f8:200,25000:f9:250`).

## Where files go

The default directory is `$XDG_DATA_HOME/blackkat/savestates`, or
`~/.local/share/blackkat/savestates` if `XDG_DATA_HOME` is unset
(on macOS `~/Library/Application Support/blackkat/savestates`).

`PS2X_SAVESTATE_PATH` overrides that directory (create it first). Use a path under `/tmp` for tests so the default dir is not written.

## What F9 loads

F9 uses the first path that is set, in this order:

1. An explicit load path set by the runtime (`g_loadPath`)
2. The last file this process dumped (`g_lastDumpPath`, so F9 after F8 reloads what you just saved)
3. `PS2X_SAVESTATE_LOAD` (a full file path; also used to load a state at startup)
4. The newest valid `.bkss` in the save-state directory

A file is valid when it starts with the `BKSS` magic and can be parsed as version 2.

After a successful F9, F8 still works (the dump request is re-armed). Loading after a full relaunch uses (3) or (4).

## Related

The in-game save menu clock uses the PS2 RTC, which this port reports as JST (UTC+9). The
OSD timezone (from the host, e.g. Europe/Athens) is then applied by the game. See
`config/runtime_issues.md` for the CGR-6 / CGR-7 notes.
