# Local messaging job

Build the `typed_elf` target to produce `solaros_native_local_sync.job.elf`.
Install from a signed example catalog containing the job and its dependency,
[messaging-local](../messaging-local/).

```text
pkg install local-sync
job start local-sync
job status local-sync
pkg unload messaging-local
job stop local-sync
pkg unload messaging-local
```

The first unload fails while the worker holds the library lease. Stopping
the job releases the lease and the second unload succeeds. See
[Local messaging](../../../doc/manual/messaging.local.md) to connect two
instances and exchange messages.
