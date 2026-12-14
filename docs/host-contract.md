# Host contract

The library replicates an application only if the application and its host obey
these rules. The library cannot enforce most of them at compile time.

## The state machine

Implement `vsr::StateMachine` (`include/vsr/interfaces.hpp`):

1. **`Execute` is deterministic.** The same operations in the same order must
   produce the same replies and state on every replica:
   - Use `Operation::timestamp_ns_` instead of the local clock.
   - Seed random numbers from `op_` and `timestamp_ns_`.
   - Do not read files, the network, the environment, or a thread identifier.
   - Do not depend on memory addresses or hash-table iteration order.
2. **`Execute` has no external effect.** Each replica executes every operation
   and replays operations after a restart. Record external intent in state and
   execute it in a separate process with its own retry and deduplication.
3. **`Execute` replies to every body**, including bodies it cannot parse. Never
   throw or abort: the same body would stop every replica.
4. **`Snapshot` produces identical bytes on every replica** for the same state.
   Serialize containers in a fixed order and write no pointers.
5. **`Restore(Snapshot())` reproduces the same state.**
6. **Upgrades preserve old execution.** Replicas must not run different
   application versions at the same time (no rolling upgrades in version 1).

## The host loop

- Call `Replica` from one thread.
- Call `Flush` after each batch of `OnMessage` and `Submit` calls; no
  acknowledgement or reply leaves before `Flush`.
- `Storage::Sync` must be a real durability barrier (`fdatasync` with the device
  write cache flushed).
- If `Replica::GetStatus() == Status::Halted`, stop and restart the process; do
  not continue with the same `Replica` object.
- Give each replica its own storage. Never copy one replica's storage file to
  another replica.

## Clients

Use `vsr::ClientCore` (`include/vsr/client_core.hpp`) or `vsr::io::Client` when
possible. A custom client protocol calling `Replica::Submit` must obey:

- Use a non-zero client identifier. Register before the first operation with
  request 0, session 0, and an empty body. Pass the reply's `session_` on every
  later request.
- Assign sequential request numbers 1, 2, 3, ... with at most one request in
  flight per client.
- On timeout, retry the same request number so the operation executes at most
  once.
- Size `Config::clients_max_` above the peak active client count. If the table
  fills, the session with the oldest commit is removed; a request without a
  session gets `Eviction` (`SubmitResult::NoSession`), its in-flight outcome is
  unknown, and the client must register again with a new identifier.
- A client that restarts without its last request number must take a new
  identifier and register.
- Ignore an `Eviction` with a view older than the highest reply view already
  seen; a lagging replica does not know newer sessions.
