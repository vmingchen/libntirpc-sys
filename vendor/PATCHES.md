# Additional local correctness patches

These changes apply to the bundled NTIRPC source and its installed headers.
Keep the behavioral regression tests when refreshing the upstream source.

- `src/clnt_generic.c`: pin synchronous requests before releasing the reply
  lookup lock, serialize decoding with their waiter, and drain queued replies
  before request state and callback arguments can be freed. Completed replies
  take precedence over an expired wait deadline. Covered by slow-decode,
  queued-cancellation, timeout, and failure cases in `tests/native_sync_reply.c`.

- `src/clnt_simple.c`, `src/rpc_generic.c`, `src/getnetconfig.c`, and
  `src/auth_none.c`: use `pthread_once` to publish RPC/transport/netconfig
  thread keys and the AUTH_NONE singleton without unsynchronized first-use
  reads. Key creation failures prevent use of an invalid key. Covered by
  simultaneous first-use checks in `tests/native_client_init.c`; safe client
  calls can run concurrently without a wrapper-wide lock.

- `src/clnt_bcast.c`: copy only `sizeof(struct sockaddr_in)` from IPv4
  broadcast addresses instead of reading a full `sockaddr_storage`. Zero the
  destination storage so IPv6 flowinfo and unused address bytes are initialized.
  Covered by exact-sized IPv4 allocations and poisoned IPv4/IPv6 destination
  allocations in `tests/native_broadcast.c`.

- `ntirpc/rpc/xdr_inline.h`: preserve caller-owned string storage when decoding
  fails. Free only storage allocated by that decode attempt. Covered by the
  string regressions in `tests/xdr.rs`.

- `ntirpc/rpc/xdr_inline.h`: check array allocation overflow against the
  decoded count and reject zero-sized elements. Covered by the inline C
  regressions in `tests/native_xdr.c`.

- `src/rpc_callmsg.c` and `src/rpc_dplx_msg.c`: initialize authentication
  padding in the inline call and reply encoders. Covered by the sentinel-buffer encoding regression
  in `tests/xdr.rs`, including maximum-size authentication bodies.

- `src/rpc_generic.c`: size UNIX universal-address output for the bounded
  pathname and respect the transport buffer's logical length. Covered by
  guard-allocation and short-buffer regressions in `tests/native_address.c`.

- `src/rpc_generic.c`: reject malformed decimal port octets and UNIX
  pathnames that would be truncated or are not absolute. Covered by invalid
  input and valid IPv4/IPv6/UNIX round trips in `tests/native_address.c`.

- `ntirpc/rpc/xdr_inline.h`: reject a string length whose terminating NUL
  would overflow the allocation size. The allocator-counting boundary test
  in `tests/native_xdr.c` uses only a four-byte input.

## Upstream PR review and backports (2026-10-25)

Reviewed all 15 open PRs returned by GitHub's live API. The base source pin in
[UPSTREAM.md](UPSTREAM.md) is unchanged. These are backports, not upstream merges;
commit IDs below identify the reviewed revisions. Source license notices and
authorship remain with the original commits.

| PR | Reviewed commit(s) | Applied change and assessment |
| --- | --- | --- |
| [#418](https://github.com/nfs-ganesha/ntirpc/pull/418) | `4cb5ec589390226d1ad79225616a1e60d5280160` | Applied in full. Channel destruction owns the events allocation and epoll descriptor, including setup failures. Removes the loop's stale descriptor close and duplicate cleanup. Also frees worker state when `pthread_create` fails (part of this commit, although omitted from its PR description). |
| [#419](https://github.com/nfs-ganesha/ntirpc/pull/419) | `0b55bc2670c7cad8b3e3c1eb173783e4ef1071c4` | Already present as the string allocation overflow patch above; no duplicate change. |
| [#420](https://github.com/nfs-ganesha/ntirpc/pull/420) | `116bd46c7e6cffb966ad1b6d624648fd1578904b` | Applied in full. The epoll-only union access belongs inside its preprocessor guard. |
| [#421](https://github.com/nfs-ganesha/ntirpc/pull/421) | `d1781db7d81324194eb79de07bf15e4a9e5cad19`, `560e4911a2b633bb5a7362fbf2ea6702d63cd1c8` | Applied both commits. All successful transport lookups now return locked, as documented and required by the create callers. Event consumers explicitly unlock, and validation/TLS consumers release lookup references. Audited every lookup call site. |
| [#422](https://github.com/nfs-ganesha/ntirpc/pull/422) | `6eefabf8e768c4fc4372b52aa81d5edfb3422a9e` | Applied in full. All three UDP create error exits must release the caller reference acquired by lookup. |
| [#423](https://github.com/nfs-ganesha/ntirpc/pull/423) | `088640ef748b4a165916a2913479fc464e90c443` | Applied in full. Failed client negotiation destroys its embedded auth state, replacement wire verifiers free their predecessor, RPC/status failures release decoded context/token buffers, and destruction destroys the mutex. |
| [#424](https://github.com/nfs-ganesha/ntirpc/pull/424) | `c65e119542a53aa4594e0e306434b4199696b96f` | Applied in full. Interfaces can have NULL addresses; resolution, conversion, socket, encoding, and reply paths also need the added cleanup. |
| [#425](https://github.com/nfs-ganesha/ntirpc/pull/425) | `df71803e66a710d4ca4a851eb8616d64253f38ad` | Applied in full. Hash deletion and unref take the GSS context mutex, so failed replies must unlock first. Hash removal is limited to completed negotiation, matching insertion. Also frees copied context handles on three accept failures. |
| [#426](https://github.com/nfs-ganesha/ntirpc/pull/426) | `9fff1c2635bdf3c6a3e398d08f1eb77a77782c24` | Applied the two remaining fixes: accept descriptor zero at teardown and release the extra channel lookup reference on repeated registration. Other hunks are covered by #418 and #421; retain #418's single cleanup owner and `max_events` reset. |
| [#384](https://github.com/nfs-ganesha/ntirpc/pull/384) | `d8c0949b40b6d58617171d8927ced7f194259f30` | Applied with adaptation. Guard parent-scope exports using `get_directory_property(... PARENT_DIRECTORY)`, which works with the declared CMake 3.6.2 minimum. The proposed `PROJECT_IS_TOP_LEVEL` needs CMake 3.21, as the upstream review points out. |
| [#260](https://github.com/nfs-ganesha/ntirpc/pull/260) | `4f5e2a0cf0e55effe62aa7dd928b9bc677265d08` | Applied in full. Uses the type macro for three struct references in legacy man pages. No runtime change. |

The following PRs were reviewed and excluded:

| PR | Reviewed head | Reason |
| --- | --- | --- |
| [#367](https://github.com/nfs-ganesha/ntirpc/pull/367) | `b1c305b7929649a91a856efdb8b2353d354b6763` | Incomplete traversal fix. The new check occurs after other early returns and still leaves a check/destroy race. The current vendor already obtains the next node before releasing its reference. Upstream review also requests atomic handling. Do not treat this change as a complete concurrency fix. |
| [#364](https://github.com/nfs-ganesha/ntirpc/pull/364) | `03cf420c01f717c057eda4b00e56ba757a5e8802` | RDMA is disabled in this crate. The series mixes fixes and refactoring; its callback cap separately reads and increments the active count, so concurrent callers can exceed the cap. Bounds checks also occur after the read-list loop condition dereferences the entry. It needs further work and RDMA runtime validation. |
| [#417](https://github.com/nfs-ganesha/ntirpc/pull/417) | `4ae160340f0b70f78b1e11aeaf62a4d3856f9ee4` | Overlaps #364 and has the same concerns. A tester reports new I/O hanging after completion queue requests. Requires RDMA hardware validation before backporting. |
| [#411](https://github.com/nfs-ganesha/ntirpc/pull/411) | `3b9c0e5aa0174f20981a8a058a8ac166d1df0e2f` | New Linux zero-copy transmit feature, not a targeted bug fix. Changes public struct layouts and adds completion/buffer lifetime machinery and application prerequisites. Outside this correctness backport. |

Behavioral regressions run through `bash tests/check-native-xdr.sh`:

- `native_transport.c`: existing-entry lookup lock ownership, same/different
  transport validation without reference growth, and repeated UDP create failures.
- `native_evchan.c`: events ownership, idempotent teardown with descriptor reuse,
  descriptor zero, and repeated registration without channel reference growth.
- `native_broadcast.c`: synthetic interfaces without addresses, failed address
  resolution, and failed multicast conversion with balanced allocation/free.
- `native_gss_client.c`: failed negotiation releases auth state and repeated
  verifier validation retains only the latest buffer.
- `native_gss_server.c`: injected display/MIC/checksum-length failures release
  copied contexts; failed replies after complete and continuing negotiation
  return without deadlock and destroy the context exactly once.

The GSS regressions inject mechanism failures and do not require a KDC. They
do not replace successful RPCSEC_GSS integration against a server and KDC.
TLS reference changes are reviewed but not exercised at runtime because TLS is
disabled. RDMA remains disabled. The native runner limits each fixture to 30
seconds so lock regressions fail instead of hanging CI.

## Further upstream PR review (2026-11-03)

- [#427](https://github.com/nfs-ganesha/ntirpc/pull/427), reviewed and backported
  at `c35afae85c5d6148b5d9048516a3c322d3d3d3fb`: install TCP transport callbacks
  before the accept path can reject and destroy a transport. Guard missing
  callback tables and optional destroy/unref callbacks during release and
  destruction. This composes with the #421 lookup locking/reference changes
  and the existing transport and event-channel backports above.
  `tests/native_tcp_teardown.c` exercises the actual TCP implementation with
  controlled lookup, accept, event, and scheduling boundaries. It covers NULL
  callback tables, empty callback tables, failed socket/network-information
  initialization, rejected accepted transports, inherited user cleanup callbacks,
  descriptor closure, and once-only destruction. Before the backport, each of
  the four failure scenarios crashes; after it, all scenarios pass.

  **Scope limitation:** the PR description also claims stale-transport cleanup
  using `svc_xprt_clear()`, but that change is absent from the reviewed diff.
  The two `makefd_xprt()` initialization failures still leave a table reference
  and no subtype destructor. NULL guards prevent the teardown crash; they do
  not reclaim those allocations or remove stale entries. The regression fixture
  explicitly frees its mock-owned partial transport rather than claiming that
  the backport fixes this separate cleanup problem.

- [#428](https://github.com/nfs-ganesha/ntirpc/pull/428), reviewed at
  `accb0ed7b32968f82242578ce76eae593066f419`: **deferred, not applied**.
  The proposed lock placement addresses a real race: a final protection-domain
  decrement can reach zero while the domain remains discoverable in the shared
  list, allowing another transport to increment its reference count before it
  is removed and freed. Holding the list lock across decrement and removal
  serializes that operation with `rpc_rdma_pd_by_verbs()` lookup/reference
  acquisition. Destruction remains outside the lock, and both decrement outcomes
  unlock. This does not establish safety for concurrent operations on the same
  transport; the existing transport-lifetime assumptions still apply.
  RDMA is disabled by `build.rs`, and the review environment has no RDMA devices.
  Adoption requires an RDMA-enabled build and hardware validation of concurrent
  protection-domain acquisition/release and repeated transport destruction.

## Further upstream PR review (2026-11-07)

- [#429](https://github.com/nfs-ganesha/ntirpc/pull/429), reviewed at
  `dc99703f3a0b0a97ebcdedb125ec8cc46f156959`: **applied with corrections**.
  `svc_ioq_write_submit()` makes a queued `ioq_wpe` visible on `writeq` before
  setting `IOQ_FLAG_WORKING`, so `clear_requests()` can free the `xdr_ioq`
  while its work-pool callback is still pending. The fix marks the entry and
  installs the callback while holding `writeq.qmutex`, before insertion.
  `clear_requests()` must not wait for `WORKING` while holding that mutex, or
  the callback cannot acquire it to finish. A still-queued work entry is
  cancelled during teardown; an already-running entry is awaited.

  The reviewed diff alone is not sufficient:

  * It only marks the entry when it submits a work item. An active writer can
    still drain and free an entry that another thread also submitted, and the
    queued callback then uses the freed `xdr_ioq`. The backport gives
    `svc_ioq_write()` the xioq whose callback it is running, stops at entries
    owned by a different work item, and does not submit a second work item
    while `SVC_XPRT_FLAG_IOQ_WRITING` is set. The writer clears that flag under
    `writeq.qmutex` after confirming the queue is empty, so a concurrent
    submit either takes ownership or leaves its entry for the active writer.
  * `WORKING` must only be cleared for the xioq actually owned by the running
    callback. Clearing every queued entry on an early-destroyed return, or
    clearing after re-arming an `EWOULDBLOCK` send event, can discard the mark
    for a newly queued retry task. The backport clears ownership before the
    re-arm and only for the callback's own xioq.
  * `work_pool_submit()` now reports failure while the pool is draining, under
    the pool mutex, instead of returning success after dropping the entry and
    leaving `WORKING` set forever.
  * Cancelling a queued EPOLLOUT callback must release the transport reference
    taken for that event. Cancellation returns the removed callback identity
    while holding the pool mutex, allowing teardown to distinguish it from an
    ordinary queued write without racing callback publication.

  `tests/native_ioq_teardown.c` runs the real submit, teardown, and work-pool
  cancellation paths with a pool that has no workers. Before the fix it aborts
  because the submitted xioq is not marked while queued; it also verifies that
  an active writer does not trigger a second submission and that cancelling a
  send-event callback drops its event reference. After the fix the queued
  callback is cancelled and both the work queue and `writeq` are empty.

## Stream RPC receive record limit

- [#431](https://github.com/nfs-ganesha/ntirpc/pull/431), backported from
  `d8fe3b9ecd0edbc0ee88527eebf4899405720038`: check the record budget before
  allocating each fragment. Track the cumulative fragment bytes and reset
  the budget when a complete record leaves the receive queue. The 4 MiB
  default covers the vNFS session reply budget, including RPC headers. The
  same code receives stream RPC calls and replies. Both record-limit
  controls require positive values. `tests/native_tcp_teardown.c` checks
  the default, single and cumulative boundaries, and listener configuration.

## XDR units split across TCP record fragments

- [#441](https://github.com/nfs-ganesha/ntirpc/pull/441), backported from
  `bac0ce8502a4f557b72ee3e8c4d22488e82ff7ed`: assemble a four-byte XDR
  unit across receive buffers. The backport uses aligned storage for the
  assembled unit and handles an unaligned offset in the next scalar decode.
  The bulk inline decoder falls back to scalar reads from an unaligned
  offset. `tests/native_xdr.c` covers each split offset, a unit spanning
  four fragments, a boundary between units, and a truncated unit.

## UDP addresses and RPC list decoding

- [#439](https://github.com/nfs-ganesha/ntirpc/pull/439), selected UDP changes
  from `27e74bab5991538c2937ff9e275e1bafa37c02c0`. Keep `struct netbuf` and
  the current transport layout. Use the listener's port and the destination
  in the packet info to populate the request's local socket address. Match
  IPv6 control messages at the IPv6 level and retain the interface index for
  link-local addresses. Replies use the received peer address length and omit
  packet info if it was unavailable or truncated. On dual-stack sockets,
  prefer IPv4 packet info for its unicast reply source regardless of message
  order. For IPv6 multicast or a mapped destination with only IPv6 packet
  info, retain the interface and let the kernel select the source address.
  `tests/native_udp_address.c` covers these cases with simulated syscalls.

- [#440](https://github.com/nfs-ganesha/ntirpc/pull/440), list limits from
  `03abac6175b019c393bc459db07f98582874555e`. Reject a node beyond 1,048,576
  before allocating it in the portmapper, rpcbind map, and rpcbind entry
  decoders. Keep the existing `xdr_reference` and `xdr_pointer` signatures.
  Encoding and freeing remain unrestricted. Save the next portmapper node
  before freeing the current one and discard partial `rpcb_getmaps` results
  on failure. `tests/native_rpc_lists.c` uses a reduced limit to exercise all
  three decoders and cleanup paths.
