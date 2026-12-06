# Scripting example

`addon_host_example.cpp` is a host running addons, as an application does.
It is built whenever libarude is the top-level project and scripting is on
(`ARUDE_BUILD_SCRIPT_EXAMPLES`), and runs as a CTest test:

```sh
ninja -C build arude_addon_host_example
ctest --test-dir build -R addon_host_example --output-on-failure
```

It copies `addons/` to a work folder, binds a module `player` with a
function `show` and a signal `position_changed`, and starts an
`addon_manager` on the copies:

| Addon | Shows |
| --- | --- |
| `greeter` | A command in the main menu, a setting, a saved variable, and a file it appends to in `data:`, which needs the permission `vfs.data` |
| `counter` | A tick at 2 Hz, a timer every second, and a connection to `player.sigs.position_changed`, with its version in a module of its own |

Then it runs the command and changes the setting, as a menu and a settings
page do, plays for a second, rewrites the counter's `version.lua` and
reloads it, and plays for another. It checks every line the addons show:
after the reload the counter's old connection and timer must be gone, and
the new code's must be there, so a reload that left anything behind fails
the test. Last it stops, which keeps the greeter's saved variables,
settings and data in the work folder.

The context runs on a clock the example moves itself, so the ticks and
timers come out the same on every run. An application drives
`context::run_due()` and `addon_manager::run_due()` from its own timer, or an
engine's thread.
