# SysMate design

The application owns its tables, selection and views on the UI thread. It replaces a table as a whole and keeps
row IDs, not pointers, across samples. Each native backend supplies records through `native.h`. The sampling timer
updates the views; the agent's listing tools use separate tables and do not start usage sampling. See
[monitoring and controls](monitoring.md) for what the counters measure.

## Windows network sampling

The Processes tab starts one ETW consumer thread because reading the trace blocks. Leaving the tab, following a
link to a missing process, or shutting down stops the trace and joins the consumer. A failed start is retried after
`SM_TRACE_RETRY_MS`; a Windows denial is not retried until the tab is shown again. The sampling, status and stop
calls run on the thread that owns the sampler.

The trace handle and TCP table are set before the consumer starts and freed after it joins. The other shared
state is under `network_lock`: PID-sorted process counters, the TCP owner slots and their full flag, and the
consumer's running and error state. The UI thread fills and sorts the spare process buffer outside the lock.
Under the lock it carries counters over only when the PID and creation time both match, then publishes the new
buffer. Allocation and reporting happen outside the lock on the UI thread. The records carry cumulative
`network_bytes`; `sm_process_rates` converts them to rates.

## Lighting I/O

USB HID lighting (EVision, Xenta and RGB Fusion) waits on the device: feature reports, their sleeps and the
acknowledgement waits. None of that runs on the UI thread. The UI thread enumerates devices and reads their
descriptors, then queues each read or change on one serial `sys` strand. Each request takes the next number for its
device from `sm_currency`; the strand writes only the job's outcome and then sets its `ready` flag atomically. The UI
thread's `poll` applies a finished job only while its number is still the device's latest, so an overtaken result is
dropped, and it reports a failure as the device's status text. A request is refused, with a reason, when the strand is
not running or its eight slots are all in use. LampArray changes go through Windows' own lighting API, which
`sm_win_lamp_poll` drains.

## Cleanup

Measuring and clearing take as long as the disk does, so one background worker does both, one pass at a time. The UI
thread sets what the pass reads before posting it and changes none of it until the pass ends. The worker writes a
place's results and then sets its `job_done` atomically, and sets `job_ended` last; the UI thread reads a result only
after its flag. Cancel and closing the window stop the pass between files.

One engine deletes for every system, and each system adds only a table of places. These rules keep it from deleting
what it should not:

- A place's own folders stay; only what they hold goes.
- Links are never followed. Only the trash has its own links deleted. A folder is checked again just before it is
  entered, since it may have become a link after it was listed.
- A file is kept until both its created and modified times are older than the place's age limit.
- A folder that holds the home folder, one of the user's own folders or the Windows folder is refused, whatever the
  environment variables say. Where a variable alone names the folder, its path must also include `Temp` or `Tmp`.
- If the home folder cannot be found, or the paths cannot be compared, the folder is refused.

Windows empties the Recycle Bin through its own calls, so none of this applies to it.

## Process identity

Finding who runs a process may ask a directory server, and checking a signature reads the whole file, so a second
background worker does both, for one process at a time. The answer is kept with the PID and creation time it was asked
for, and shown only for that process.

## Where this lives

- `src/app.c`: `show_tab` and `refresh_processes` control when process sampling runs.
- `src/native_win_network.c`: `consume_network`, `sm_win_process_network_sample`, `sm_process_sampling_stop`.
- `src/native_win_lighting.c`: `hid_queue`, `run_hid_job`, `hid_finish` and `poll_hid`: the request, strand and
  currency path.
- `src/native_cleanup.c`: the places, `walk` and `clear_entry`, and `is_protected`, which refuses a folder.
- `src/app.c`: `start_worker` makes each worker; `cleanup_worker` and `take_cleanup_results` are the two sides of a
  cleanup pass, and `check_identity` and `request_identity` those of an identity check.
- `src/model.c`: `sm_currency_next` and `sm_currency_is_latest`, the requests' numbers.
