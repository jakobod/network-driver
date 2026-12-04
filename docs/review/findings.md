# Project review, 2026-12-04

Scope: whole project (design and code) on `feature/datagram-transport-integration`, including the old uncommitted changes.

| Tests | Before the fixes | After |
|---|---|---|
| kqueue (macOS) | 23 of 123 failing | 123 pass |
| epoll (Linux) | 23 of 123 failing | 123 pass |
| io_uring build (Linux) | 28 of 147 failing | 149 pass |

"Before" is the old code with the new regression tests; the old code passed its own 99 tests on kqueue and epoll. The fixed code is also clean under AddressSanitizer/UBSan on all three backends and ThreadSanitizer on epoll. io_uring has not been run under ThreadSanitizer.

## 1. Needs your decision

Not changed, because the right behaviour is a design choice. Ordered by impact.

| # | Problem | Proposal |
|---|---|---|
| D1 | **A single connection can stop the server.** If `init` of one new connection fails, or `accept` fails (e.g. out of file descriptors), `handle_error` shuts down the whole multiplexer. | Drop only that connection. Keep `handle_error` for failures of the multiplexer itself. |
| D2 | **Shutdown has no deadline.** Pending data is now sent before stopping (see section 2). A peer that never reads therefore blocks `join()` forever. kqueue always behaved like this, epoll and io_uring now do too. | Config value `multiplexer.shutdown-timeout`, then close the remaining connections. |
| D3 | **No backpressure.** The stream transport keeps reading while its write queue grows without limit. A client that sends but never reads makes the server use more and more memory. | Stop reading above a high-water mark, continue below a low-water mark. |
| D4 | **UDP peers are never removed.** The dispatcher keeps one application per source address, and source addresses can be spoofed. | Idle timeout and maximum number of peers, plus `parent.close()`. |
| D5 | **No API for UDP servers.** The socket and transport have to be created and passed to `mpx->add` by hand (see the datagram integration test). `set_udp_port`/`udp_port_` from the old changes are unused. | `make_udp_server(mpx, port, app_factory)`, then remove `udp_port_`. |
| D6 | **`receive_policy::stop()` disconnects** instead of pausing: reading into an empty buffer returns 0, which counts as a disconnect. | Disable reading, and add a way to resume. |
| D7 | **`manager_result` has no fixed meaning.** `done` returned by an application is ignored, and so is every result of `handle_timeout`. | Define it once: `done` closes after sending, `error` closes immediately. Apply it to `consume`, `produce` and `handle_timeout`. |
| D8 | **io_uring does not cancel running operations.** A removed connection stays open until its pending read completes. Multishot accept is not re-armed if the kernel ends it. Calling `configure_next_read` outside of `consume` can reallocate a buffer the kernel is writing to. | Cancel on removal, re-arm accept when `IORING_CQE_F_MORE` is missing, apply buffer changes only between reads. |
| D9 | **Dead code.** Completely commented out: `openssl/`, `packet/packet.hpp`, `transport_adaptor` and its test. Cannot compile: `net/tls.hpp`, the rest of `packet/`, `test/net/tls.cpp`. Empty: `socket_manager_factory.hpp`, `test/net_test.cpp`, `stream_transport.cpp`. The test certificate expired in 2023. | Delete all of it, git keeps the history. Only keep TLS if you plan to continue it soon. |
| D10 | **Destroying a running multiplexer terminates the process**, because its thread is still joinable. | Call `shutdown()` and `join()` in the destructors of the backends (after D2). |
| D11 | **Four styles of error handling:** `util::error`, `error_or`, exceptions, and sentinel values. | `std::expected` for factories and parsers, exceptions only for startup. `std::format` can replace `util::format`. |
| D12 | **Duplicated logic** in the three backends (`add`, result handling) and in the stream and datagram transports (`fetch_more_data`, `done_writing`). Several of the fixed bugs were copies that had diverged. | Move the shared parts into `multiplexer_base` and `transport_base`. Keep the event/io_uring split, the models really differ. |
| D13 | **Config parser is silent.** A missing file gives an empty config, spaces inside of values are removed, and the first of two duplicate keys wins. | Throw on missing files and duplicates, only trim around key and value. |
| D14 | **The logger is not thread-safe.** Indentation and log file are shared without a lock. | Mutex in `log()`, `thread_local` indentation. |
| D15 | **io_uring is not available through `make_multiplexer`**, which always uses epoll on Linux. | Select the backend by config value. |

Smaller points:

- Timeouts cannot be cancelled.
- In `consume`, `data` becomes invalid after calling `configure_next_read` with a larger size. This is not documented.
- Calling `shutdown()` twice in quick succession from another thread can hit an already closed pipe, which terminates the process.
- A multiplexer that is never shut down leaks one pipe descriptor, and a failed io_uring `init` leaks the ring.
- `v4_endpoint::port()` is documented as network byte order but returns host byte order.
- `binary_serializer` uses the byte order of the host, so data is not portable between machines.
- `intrusive_ptr(T*)` adds a reference by default, so `intrusive_ptr(new T)` leaks.

## 2. Fixed, with a test that failed before

| Area | Problem | Test |
|---|---|---|
| Stream | A partial write corrupted all following data | `partial_writes` |
| Stream | More than 1024 queued buffers closed the connection | `many_small_buffers` |
| Stream | An empty buffer was never removed from the queue | `enqueue_empty_buffer` |
| Stream, io_uring | Enqueueing twice in a row passed freed memory to the kernel, the connection hung | `stream_transport_full_integration/1.mirror` |
| All backends | Pending data was lost on shutdown | `shutdown_sends_pending_data` |
| epoll | After the first reply, a connection was never read again and the loop used 100% CPU | `reads_again_after_writing` |
| kqueue | Data sent right before disconnecting was lost | `reads_data_sent_before_disconnect` |
| io_uring | More than 32 operations between two polls failed | `more_submissions_than_ring_entries` |
| io_uring | Managers and their sockets were never released | `releases_managers_on_destruction` |
| Timeouts | Two timeouts for the same instant became one | `timeouts_at_the_same_time` |
| Timeouts | A timeout of a closed connection threw in the event loop | `timeout_of_removed_manager` |
| Multiplexer | Kept a pointer to the config of the caller | `keeps_its_own_config` |
| UDP | Servers never received anything | `mirrors_to_each_peer` |
| UDP | One failing peer closed the socket for everyone | `failing_peer_is_isolated` |
| UDP | One datagram that cannot be sent closed the socket for everyone | `undeliverable_is_dropped` |
| UDP | Sockets were bound to the wrong port (byte-swapped twice) | `binds_to_requested_port` |
| TCP | Restarting a server failed while old connections were in TIME_WAIT | `rebind_after_restart` |
| `socket_guard` | Move assignment recursed endlessly | `move_assignment` |
| `intrusive_ptr` | Self-assignment deleted the object | `self_assignment` |
| `uri` | Copies referred to the original; a URI without scheme or with a nested URI was rejected | `copy_does_not_refer_to_source`, `optional_scheme_and_nested_uri` |
| `util::format` | Arguments containing `$&` or `{1}` were altered | `arguments_are_inserted_verbatim` |
| `config` | Negative numbers became strings, a stray `}` crashed | `parse_negative_numbers`, `parse_unbalanced_scope` |
| `binary_deserializer` | Allocated whatever size the input claimed | `rejects_impossible_container_size` |
| `cli_parser` | `--portal` matched `--port`; attached values were also parsed as options | `longform_requires_exact_match`, `attached_value_is_not_parsed_as_options` |

Build problems, confirmed by building:

- The uncommitted changes did not compile. They are completed now: the `application` concept moved to `net/application.hpp` and replaces the unused interface there, `multiplexer.enable_tcp` defaults to `true`, the playground is a mirror server, and the datagram integration test really uses UDP.
- `-Werror` also applied to googletest, which broke the build with current Clang.
- Building with logging enabled failed on all backends.
- Building with Clang on Linux failed.
- `CMakePresets.json` was invalid, so no preset worked. It also required C++26. There is a new `macos` preset.

Build setup, fixed after the review:

- D16, no tests with io_uring and assertions: Jenkins was removed. The debug presets now enable assertions, and all of them except `macos` enable io_uring.
- CMake 3.25 is now required, because `if(LINUX)` needs it.
- `configure --help` exists.
- The README no longer requires OpenSSL, which is unused while TLS is commented out.

## 3. Fixed by reading the code, without a dedicated test

- epoll: a connection reporting only a hangup or error kept the loop spinning.
- epoll: `add` from another thread changed the state of the loop directly. It uses the pipe now, like the other backends.
- kqueue: reading was not disabled during shutdown, and failed changes were handled as events.
- io_uring: errors were classified by an unrelated `errno`, temporary errors removed the connection, and waiting was interrupted by signals.
- Datagrams could be sent to the wrong address after an out-of-order completion.
- Datagrams of different peers could be merged if a minimum read size was configured.
- The flags and the manager count that are read from other threads are atomic now.
- The write buffer cache was limited by the wrong setting (10,000 instead of 10 buffers).
- Existing tests: `handle_write_event` compared nothing, and the io_uring tests used a mock as if it was a real multiplexer.

## 4. Changed behaviour

- `shutdown()` sends pending data first on all backends (see D2).
- `configure_next_read` has no effect for UDP. Each datagram is delivered on its own and as a whole.
- The multiplexer copies the config, so later changes to the original are not seen.
- Long command line options have to match exactly.

## 5. Checked and wrong

- "Compile definitions do not reach the library": they do, according to `compile_commands.json`.
