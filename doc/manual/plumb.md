+++
id = "plumb"
title = "Plumb application routing"
section = "service"
summary = "Open files and URLs in the appropriate application"
aliases = ["plumb-routing"]
keywords = "plumb routing open files urls links edit web less reader shortcut ctrl+p"
packages_any = ["job_plumb"]
+++
# Plumb application routing

Plumb sends a file or URL from one application to another according to a set
of routes. It is included in the `full` and `writerdeck` firmware profiles
and can be enabled in custom builds with the `plumb` group.

## Start Plumb

The job starts stopped. Start it when you want to use application routing,
or add the start command to your [startup script](storage.md#startup-script).

```text
job start plumb
job status plumb
job stop plumb
```

## Routing files and URLs

Press Ctrl+P in a participating application while Plumb is running.

| Application | What is sent |
| --- | --- |
| Shell | Path or URL on the input line |
| Files | Selected file |
| Less | Viewed file and byte position |
| Web | Selected link or current page URL |
| Edit | Selected path or URL text |

Web retains Ctrl+U for clearing its address field. Plumb's shortcut works
on the page outside address, search, and form editing. When a selected link
routes to Web, Web follows it in the current session.

You can also route from the shell, specifying a target or an editor position
when needed:

```text
plumb notes.txt
plumb https://example.org/
plumb to:edit path:notes.txt line:12 col:3
plumb to:edit path:notes.txt position:+12:3
```

Relative paths use the calling directory. Line and column positions start
at one. A `+CURSOR` position is a byte offset. If an application is busy,
a focused launch may be rejected to preserve its existing session.

## Customize routes

Save a UTF-8 configuration on storage and select it when starting the job:

```text
job stop plumb
job start plumb --config /sdcard/plumb.conf
```

The default configuration is:

```text
key ctrl+p
scheme http: web
scheme https: web
ext .md edit
ext .txt edit
ext .log less
ext .epub reader
```

An explicit `to:` target takes precedence, followed by the URL scheme and
then the file extension. The first matching route wins. Schemes and
extensions are case-insensitive. Targets are available applications or
installed ROM slugs. Blank lines and lines beginning with `#` are ignored.
Use `key ctrl+LETTER` to choose another shortcut that is available in the
participating applications. Restart the job to load changes.

The configuration supports up to 32 routes and 32 targets in 4096 bytes.
For a compatible receiver, `target APP /absolute/directory` stages requests
as an `open` file in that directory. A `focus:no` request can then be
consumed the next time the receiver opens. Edit supports this convention
and preserves unsaved text. Ordinary argument launches use
`target APP -` (the default).

## Quick reference

`job start plumb [--config FILE]` enables routing. Press Ctrl+P or run
`plumb PATH_OR_URL`; use `job stop plumb` to disable it.
