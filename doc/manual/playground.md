+++
id = "playground"
title = "Playground"
section = "app"
summary = "Browse, install, uninstall, and run community Python, Lua, LiveScript, and C applications"
aliases = ["community-apps"]
keywords = "playground catalog python lua livescript c tinycc games utilities download install run"
packages_any = ["app_playground"]
+++
# Playground

`playground` is the catalog browser for community Python, Lua, LiveScript, and C
applications. It downloads one catalog from the configured repository and
presents its categories as a foldable tree. The catalog distributes source and
assets.

On ESP32-S3 firmware with native modules, use `pkg install lua` to add Lua
when it is absent. Playground detects either the installed or built-in
runtime. You can return to the saved Playground catalog after installation.
Boing also needs `pkg install jet`. On an ESP32-S3 with PSRAM and native
module support, use `pkg install livescript` to enable LiveScript apps.
Refresh the catalog to find the examples.

```text
pkg install livescript
playground refresh
playground install hello-livescript
playground run hello-livescript
```

On touch-enabled displays, LiveScript touch controls require SolarOS 4.19.8
or later and LiveScript 0.10.0 or later. LiveScript sessions can also suspend
and resume when the runtime opts in. See the
[LiveScript guide](https://github.com/nilseuropa/solaros-livescript#readme).

On ESP32-S3 with PSRAM, Playground can also build C projects using the
built-in `cc` compiler or the `cc` package. Try `playground install hello-c`
followed by `playground run hello-c`. See the [C guide](c.md#build-a-project)
for project files and installed library dependencies.

Start the browser:

```text
playground
playground search QUERY...
playground install APP-ID [auto|flash|sd]
playground run APP-ID [ARG...]
playground delete
playground reload
playground refresh
playground storage [flash|sd]
```

Opening the TUI loads the saved local catalog without accessing the network.
Press `r` in the tree, or run `playground refresh`, to download and save the
current catalog. Run `playground reload` to explicitly reload the saved copy.
Press `/` to search names, descriptions, authors, tags, and categories.

`playground delete` recursively deletes the catalog and every installed
Playground application from the configured storage target, then clears the
loaded catalog from memory. It retains the configured source and storage
preferences. It also removes the legacy hidden `.solar/playground` directory
when present.

The same operations are available directly from the shell. `search` prints
matching catalog IDs, runtimes, names, and installation markers. `install`
downloads and verifies one ID to the configured filesystem, or to an explicit
`flash` or `sd` target. The omitted and `auto` targets both use the persistent
Playground storage setting. `run` resolves the installed manifest and launches
the matching runtime directly from local storage. Python receives additional
arguments through `sys.argv`, Lua through `arg`, and C through `main(argc, argv)`.
LiveScript scripts currently take no script arguments.
For example:

```text
playground run qr-share --file /notes/wifi.txt
```

Every valid installed application also becomes a command named by its ID. For
example, installing `qr-share` makes this equivalent:

```text
qr-share --file /notes/wifi.txt
```

Playground rebuilds these aliases automatically in the managed
`/.shell/playground` file after installation, update, uninstall, bulk deletion,
and service initialization. User aliases in `/.shell/alias` take precedence;
native firmware commands and applications cannot be replaced by a Playground
alias. Use `playground run APP-ID` if an application ID has such a collision.

`--file PATH` is the canonical optional convention for a Playground script's
primary input file. After `--file`, Tab completes filesystem paths. This also
works through a multi-token alias such as `run playground run`.

After the catalog is loaded, Tab completes application IDs for `install` and
installed IDs for `run` without keeping a second catalog list in memory. The
generated direct commands participate in normal command completion even when
the catalog is not loaded.

Opening the Playground TUI never accesses the network automatically. It shows
the catalog saved by the last successful refresh. Press `r` or run `playground
refresh` when you explicitly want to download the current catalog.

Application markers:

- `[ ]` is available but not installed.
- `[I]` is installed at the catalog version.
- `[U]` has an update available.
- `[!]` cannot run on this board or firmware.

Select an application and press `i` to install or update it directly from the
catalog tree. Press `u` to uninstall an installed application after
confirmation. The same actions are available after pressing `Enter` or `Right`
for details; `r` runs an installed copy.

When an update switches an app to a different runtime, Playground removes
copies with the same app ID and an equal or older version from the other
runtime directories on mounted flash and SD storage. Removal starts after
the new installation succeeds. Settings saved inside the old app directory
are removed with that copy.

Playground shows progress in a popup during a catalog refresh or app
installation. The popup names the current stage and shows a percentage when
available. Press `Esc` to cancel a refresh or installation in progress.

The catalog and default application installations live on the persistent
storage target. Without a saved preference, Playground selects SD when it is
mounted and flash otherwise. Inspect or change the setting with:

```text
playground storage
playground storage flash
playground storage sd
```

The saved catalog lives at:

```text
<configured-filesystem>/playground/catalog.json
<configured-filesystem>/playground/catalog.source
```

Installed files live on the selected filesystem:

```text
<filesystem>/playground/python/APP-ID/
<filesystem>/playground/lua/APP-ID/
<filesystem>/playground/livescript/APP-ID/
<filesystem>/playground/c/APP-ID/
```

SD installations take precedence when the same application also exists in
flash. Changing the storage setting does not migrate an existing catalog or
installed applications. Refresh the catalog after changing it. When `sd` is
configured, the SD card must be mounted to load or refresh the catalog and to
install applications.

## Sources and safety

The default catalog is generated by
`github.com/nilseuropa/solar_os_playground`. Use a compatible fork by setting
either its GitHub repository URL or the URL of its generated catalog.

```text
playground source
playground source https://github.com/example/solar_os_playground
playground source https://example.invalid/path/dist/catalog-v3.json
playground source reset
```

Use the full URL to a fork or self-hosted `catalog-v3.json` to include
C entries. Version 2 includes LiveScript, Python, and Lua. GitHub repository shorthand resolves to
`main/dist/catalog.json`. The official source selects the extended catalog
automatically. SolarOS remembers the selected source. Each archive is checked
against the exact size and SHA-256
digest declared by the downloaded catalog before installation.
Playground stages each installation and builds LiveScript and C apps after
extraction. The previous installation remains usable if the build fails or
installation is cancelled. Successful builds launch their locally generated
executables. LiveScript rebuilds a missing or stale binary from the installed
source when the app launches.

Playground scripts run with the privileges of their runtime. Only use
repositories and applications whose maintainers you trust.

A foreground Python or Lua application can use `solaros.input` to receive touch, mouse, and joystick events routed
to its session; a script launched by a headless source runner cannot receive
that foreground event stream.

## Controls

- `Up`/`Down`, `Page Up`/`Page Down`, `Home`/`End`: navigate.
- `Enter`, `Space`, `Left`, `Right`: fold categories or open details.
- `/`: search the current catalog.
- `r`: refresh in the tree, or run from details.
- `i`: install or update the selected application from the tree or details.
- `u`: uninstall the selected application from the tree or details, after confirmation.
- `Esc`: cancel or go back in nested views; exit from the catalog tree.
- `q` or the app-exit key: exit.

## Quick reference

Run `playground` to browse the configured catalog. Use `/` to search, `Enter`
for details, `i` to install, `u` to uninstall, and `r` to run. Refresh with
`r` in the tree or `playground refresh`; use `playground reload` to load the
saved catalog without a network request. Use `playground source [URL|reset]` to
inspect or change the catalog source, and `playground storage [flash|sd]` to
choose persistent catalog and application storage. Packages are hash-checked
but scripts are not sandboxed. Shell automation can use `playground search
QUERY`, `playground install ID [auto|flash|sd]`, `playground run ID [ARG...]`, and
`playground delete`. Installed IDs are also automatic shell commands backed by
`/.shell/playground`. Active scripts can read foreground pointer and axis events
through solaros.input.
