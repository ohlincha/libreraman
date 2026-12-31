# LibreRaman for AI agents and scripts

LibreRaman must be running. `LibreRamanCLI --remote COMMAND` drives its window; what was done is written in its log.

- `status`, `measure`, `series`, `progress`, `job`, `stop`, `spectra`, `spectrum`, `peaks`, `standards`, `log`, `info`: measuring; `--json` for JSON
  (cpp/README.md, "Automation").
- Everything else answers JSON: `"ok"`, or `"error"` with `"choices"`. Exit code 0 ok, 1 not done, 3 LibreRaman not running, 4 not allowed.
  - `commands [TEXT]`: all commands with help, value, unit, limits and choices. Start here.
  - `state`, `page NAME`, `open FILE...`, `wait [SECONDS]`, `picture FILE.png`, `simulator on|off`, `quit`.
  - `PAGE.CONTROL [VALUE]`: without VALUE it tells the value or the table; a button is pressed.
  - Tables: `select ROW...`, `open ROW`, `check ROW on|off`, `set ROW COLUMN TEXT`, `menu ROW`. Plots: `zoom FROM TO`, `all`, `click X`, `save FILE`.
- A question comes back as an error with its choices: `answer CHOICE`, or give it at once: `--answer CHOICE`, also for file names
  (`--answer FILE`). An existing file needs `--replace`.

Laser: measuring needs Instrument > Allow remote measurements, which can only be switched on at the instrument, a user signed in there,
ARM and a closed compartment. `stop` always works. Do not answer a question about the laser or the sample for the user.

The command names are listed in cpp/tests/golden/window-commands.txt. A new control needs a new line there (`WRITE_GOLDEN=1 gui_test_commands`).
