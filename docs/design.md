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

## Where this lives

- `src/app.c`: `show_tab` and `refresh_processes` control when process sampling runs.
- `src/native_win_network.c`: `consume_network`, `sm_win_process_network_sample`, `sm_process_sampling_stop`.
