# Use libvsr in another project

Read [docs/host-contract.md](host-contract.md) for application and host rules,
and [docs/design-decisions.md](design-decisions.md#not-in-version-1-todo) for
version 1 limits before integrating libvsr.

## Add it to the build

There is no install target. Add the source tree with `FetchContent` or
`add_subdirectory`:

```cmake
include(FetchContent)
FetchContent_Declare(libvsr GIT_REPOSITORY <libvsr URL> GIT_TAG <commit>)
set(VSR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(VSR_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(libvsr)

target_link_libraries(my_server PRIVATE vsr_io)  # or vsr for path B
```

Pin a commit. The storage format and the wire format can change before version 1
is complete.

## Select a path

| Path | Use it when | Entry points |
|------|-------------|--------------|
| A (`vsr_io`) | Linux, IPv4-only TCP, and one storage file per replica are sufficient. | `vsr::io::Server`, `vsr::io::Client` (`examples/kv_server.cpp`, `examples/kv_client.cpp`). Call `Client::Resume` on `ClientError::Timeout`. |
| B (`vsr`) | You have your own network, storage, event loop, or client protocol. | `vsr::Replica`, `vsr::ClientCore`, `include/vsr/interfaces.hpp`, and optionally `vsr::io::FileStorage`. |

## Verify a host application

Link `vsr_sim_lib` (`add_subdirectory(libvsr EXCLUDE_FROM_ALL)`) and implement
`vsr::sim::Application` (`sim/include/vsr/sim/simulation.hpp`) to run your state
machine under simulated crashes, partitions, and snapshot transfers. See
`SumApplication` in `tests/simulation_test.cpp`.
