#include "vsr/client_core.hpp"
#include "vsr/config.hpp"
#include "vsr/interfaces.hpp"
#include "vsr/message.hpp"
#include "vsr/replica.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <span>
#include <vector>

// Verifies the zero-allocation contracts:
// - `Replica` allocates all memory in `Replica::Open`.
// - `ClientCore` allocates all memory in its constructor.

namespace
{

std::atomic<bool> g_counting{false};
std::atomic<std::uint64_t> g_allocations{0};

void RecordAllocation() noexcept
{
  if (g_counting.load(std::memory_order_relaxed))
  {
    g_allocations.fetch_add(1, std::memory_order_relaxed);
  }
}

[[nodiscard]] void *AllocateBytes(std::size_t p_bytes) noexcept
{
  RecordAllocation();
  return std::malloc(p_bytes == 0 ? 1 : p_bytes);
}

[[nodiscard]] void *AllocateAligned(std::size_t p_bytes, std::size_t p_alignment) noexcept
{
  RecordAllocation();
  const std::size_t alignment = p_alignment < sizeof(void *) ? sizeof(void *) : p_alignment;
  const std::size_t size =
      p_bytes == 0 ? alignment : ((p_bytes + alignment - 1) / alignment) * alignment;
  return std::aligned_alloc(alignment, size);
}

} // namespace

void *operator new(std::size_t p_bytes)
{
  void *const memory = AllocateBytes(p_bytes);
  if (memory == nullptr)
  {
    std::abort();
  }
  return memory;
}

void *operator new[](std::size_t p_bytes) { return ::operator new(p_bytes); }

void *operator new(std::size_t p_bytes, const std::nothrow_t &) noexcept
{
  return AllocateBytes(p_bytes);
}

void *operator new[](std::size_t p_bytes, const std::nothrow_t &) noexcept
{
  return AllocateBytes(p_bytes);
}

void *operator new(std::size_t p_bytes, std::align_val_t p_alignment)
{
  void *const memory = AllocateAligned(p_bytes, static_cast<std::size_t>(p_alignment));
  if (memory == nullptr)
  {
    std::abort();
  }
  return memory;
}

void *operator new[](std::size_t p_bytes, std::align_val_t p_alignment)
{
  return ::operator new(p_bytes, p_alignment);
}

void *operator new(std::size_t p_bytes, std::align_val_t p_alignment,
                   const std::nothrow_t &) noexcept
{
  return AllocateAligned(p_bytes, static_cast<std::size_t>(p_alignment));
}

void *operator new[](std::size_t p_bytes, std::align_val_t p_alignment,
                     const std::nothrow_t &) noexcept
{
  return AllocateAligned(p_bytes, static_cast<std::size_t>(p_alignment));
}

void operator delete(void *p_memory) noexcept { std::free(p_memory); }

void operator delete[](void *p_memory) noexcept { std::free(p_memory); }

void operator delete(void *p_memory, std::size_t) noexcept { std::free(p_memory); }

void operator delete[](void *p_memory, std::size_t) noexcept { std::free(p_memory); }

void operator delete(void *p_memory, std::align_val_t) noexcept { std::free(p_memory); }

void operator delete[](void *p_memory, std::align_val_t) noexcept { std::free(p_memory); }

void operator delete(void *p_memory, std::size_t, std::align_val_t) noexcept
{
  std::free(p_memory);
}

void operator delete[](void *p_memory, std::size_t, std::align_val_t) noexcept
{
  std::free(p_memory);
}

namespace
{

class ScopedAllocationGuard final
{
public:
  ScopedAllocationGuard() noexcept
  {
    g_allocations.store(0, std::memory_order_relaxed);
    g_counting.store(true, std::memory_order_relaxed);
  }

  ~ScopedAllocationGuard() noexcept { g_counting.store(false, std::memory_order_relaxed); }

  ScopedAllocationGuard(const ScopedAllocationGuard &) = delete;
  ScopedAllocationGuard &operator=(const ScopedAllocationGuard &) = delete;
  ScopedAllocationGuard(ScopedAllocationGuard &&) = delete;
  ScopedAllocationGuard &operator=(ScopedAllocationGuard &&) = delete;

  [[nodiscard]] std::uint64_t Count() const noexcept
  {
    return g_allocations.load(std::memory_order_relaxed);
  }
};

class FixedStorage final : public vsr::Storage
{
public:
  explicit FixedStorage(std::span<std::byte> p_buffer) noexcept : buffer_(p_buffer) {}

  [[nodiscard]] std::expected<void, vsr::StorageError> Read(std::uint64_t p_offset,
                                                            std::span<std::byte> p_out) override
  {
    if (p_offset + p_out.size() > buffer_.size())
    {
      return std::unexpected(vsr::StorageError::Io);
    }
    std::memcpy(p_out.data(), buffer_.data() + p_offset, p_out.size());
    return {};
  }

  [[nodiscard]] std::expected<void, vsr::StorageError>
  Write(std::uint64_t p_offset, std::span<const std::byte> p_bytes) override
  {
    if (p_offset + p_bytes.size() > buffer_.size())
    {
      return std::unexpected(vsr::StorageError::Io);
    }
    std::memcpy(buffer_.data() + p_offset, p_bytes.data(), p_bytes.size());
    return {};
  }

  [[nodiscard]] std::expected<void, vsr::StorageError> Sync() override { return {}; }

private:
  std::span<std::byte> buffer_;
};

class FixedBus final : public vsr::MessageBus
{
public:
  void SendToReplica(std::uint8_t, std::span<const std::byte>) override {}

  void SendToClient(std::uint64_t, std::span<const std::byte> p_message) override
  {
    const auto decoded = vsr::DecodeMessage(p_message);
    if (!decoded)
    {
      return;
    }
    if (decoded->header_.command_ == vsr::Command::Reply)
    {
      last_reply_op_ = decoded->header_.op_;
      reply_count_ += 1;
    }
    else if (decoded->header_.command_ == vsr::Command::Eviction)
    {
      eviction_count_ += 1;
    }
  }

  std::uint64_t last_reply_op_ = 0;
  std::uint64_t reply_count_ = 0;
  std::uint64_t eviction_count_ = 0;
};

class FixedStateMachine final : public vsr::StateMachine
{
public:
  [[nodiscard]] std::size_t Execute(const vsr::Operation &p_operation,
                                    std::span<const std::byte> p_body,
                                    std::span<std::byte> p_reply) override
  {
    state_ += p_operation.op_ + p_body.size();
    std::memcpy(p_reply.data(), &state_, sizeof(state_));
    return sizeof(state_);
  }

  [[nodiscard]] std::expected<std::size_t, std::monostate>
  Snapshot(std::span<std::byte> p_out) override
  {
    if (p_out.size() < sizeof(state_))
    {
      return std::unexpected(std::monostate{});
    }
    std::memcpy(p_out.data(), &state_, sizeof(state_));
    return sizeof(state_);
  }

  [[nodiscard]] bool Restore(std::span<const std::byte> p_snapshot) override
  {
    if (p_snapshot.size() != sizeof(state_))
    {
      return false;
    }
    std::memcpy(&state_, p_snapshot.data(), sizeof(state_));
    return true;
  }

private:
  std::uint64_t state_ = 0;
};

[[nodiscard]] bool CheckReplicaNoAllocAfterOpen()
{
  vsr::Config config;
  config.cluster_ = 7;
  config.replica_count_ = 1;
  config.replica_ = 0;
  config.body_bytes_max_ = 64;
  config.pipeline_max_ = 2;
  config.clients_max_ = 4;
  config.log_slot_count_ = 8;
  config.checkpoint_interval_ = 4;
  config.snapshot_bytes_max_ = 256;

  const std::uint64_t storage_bytes = vsr::StorageBytes(config);
  std::vector<std::byte> backing(storage_bytes);
  FixedStorage storage{backing};
  if (!vsr::Format(storage, config))
  {
    std::fputs("FAIL: Format failed\n", stderr);
    return false;
  }

  FixedBus bus;
  FixedStateMachine state_machine;
  auto opened = vsr::Replica::Open(config, storage, bus, state_machine);
  if (!opened)
  {
    std::fputs("FAIL: Replica::Open failed\n", stderr);
    return false;
  }
  vsr::Replica &replica = *opened;

  constexpr std::array<std::byte, 4> kBody{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
  std::array<std::byte, vsr::kHeaderBytes + kBody.size()> request_packet{};
  vsr::Header request_header{};
  request_header.cluster_ = config.cluster_;
  request_header.command_ = vsr::Command::Request;
  request_header.client_ = 5;
  request_header.request_ = 1;
  std::array<std::uint64_t, 6> sessions{};

  std::uint64_t allocations = 0;
  {
    ScopedAllocationGuard guard;

    // Register 5 clients (exceeds clients_max_=4, triggering eviction and checkpointing).
    for (std::uint64_t client = 1; client <= 5; ++client)
    {
      if (replica.Submit(client, 0, 0, {}) != vsr::SubmitResult::Accepted)
      {
        std::fputs("FAIL: registration Submit not accepted\n", stderr);
        return false;
      }
      replica.Flush();
      sessions[client] = bus.last_reply_op_;
    }

    // Submit normal operations, a duplicate, an evicted client, an encoded message, and ticks.
    if (replica.Submit(5, 1, sessions[5], kBody) != vsr::SubmitResult::Accepted)
    {
      std::fputs("FAIL: operation Submit not accepted\n", stderr);
      return false;
    }
    replica.Flush();

    if (replica.Submit(5, 1, sessions[5], kBody) != vsr::SubmitResult::Duplicate)
    {
      std::fputs("FAIL: duplicate Submit not detected\n", stderr);
      return false;
    }
    if (replica.Submit(1, 1, sessions[1], kBody) != vsr::SubmitResult::NoSession)
    {
      std::fputs("FAIL: evicted client Submit not refused\n", stderr);
      return false;
    }

    request_header.session_ = sessions[5];
    request_header.request_ = 2;
    const std::size_t packet_bytes = vsr::EncodeMessage(request_header, kBody, {}, request_packet);
    replica.OnMessage(std::span{request_packet}.first(packet_bytes));
    replica.OnMessage(kBody);
    replica.Tick(1000);
    replica.Flush();

    allocations = guard.Count();
  }

  if (replica.CheckpointOp() == 0 || bus.eviction_count_ == 0 || bus.reply_count_ < 7)
  {
    std::fputs("FAIL: Replica workload did not exercise checkpoint and eviction paths\n", stderr);
    return false;
  }
  if (allocations != 0)
  {
    std::fprintf(stderr, "FAIL: Replica performed %llu heap allocations after Open\n",
                 static_cast<unsigned long long>(allocations));
    return false;
  }
  return true;
}

[[nodiscard]] bool CheckClientCoreNoAllocAfterConstruct()
{
  vsr::ClientCoreOptions options;
  options.cluster_ = 7;
  options.seed_ = 42;
  options.replica_count_ = 3;
  options.body_bytes_max_ = 64;
  options.retry_interval_ = 10;

  vsr::ClientCore core{options};
  constexpr std::array<std::byte, 4> kBody{std::byte{9}, std::byte{8}, std::byte{7}, std::byte{6}};
  std::array<std::byte, vsr::kHeaderBytes + kBody.size()> message_buffer{};

  auto encode_reply = [&](std::uint64_t p_client, std::uint64_t p_request, std::uint64_t p_op,
                          std::uint64_t p_session,
                          std::uint32_t p_view) -> std::span<const std::byte>
  {
    vsr::Header header{};
    header.cluster_ = options.cluster_;
    header.command_ = vsr::Command::Reply;
    header.view_ = p_view;
    header.client_ = p_client;
    header.request_ = p_request;
    header.op_ = p_op;
    header.session_ = p_session;
    const std::size_t bytes = vsr::EncodeMessage(header, kBody, {}, message_buffer);
    return std::span{message_buffer}.first(bytes);
  };

  auto encode_eviction = [&](std::uint64_t p_client,
                             std::uint32_t p_view) -> std::span<const std::byte>
  {
    vsr::Header header{};
    header.cluster_ = options.cluster_;
    header.command_ = vsr::Command::Eviction;
    header.view_ = p_view;
    header.client_ = p_client;
    const std::size_t bytes = vsr::EncodeMessage(header, {}, {}, message_buffer);
    return std::span{message_buffer}.first(bytes);
  };

  bool got_reply = false;
  bool got_evicted = false;
  std::uint64_t allocations = 0;
  {
    ScopedAllocationGuard guard;

    if (!core.Request(kBody, 100))
    {
      std::fputs("FAIL: ClientCore::Request failed\n", stderr);
      return false;
    }
    static_cast<void>(core.Poll(0));
    static_cast<void>(core.OnMessage(encode_reply(core.Id(), 0, 1, 1, 1)));
    static_cast<void>(core.Poll(1));
    if (!core.Expire(100))
    {
      std::fputs("FAIL: ClientCore::Expire did not trigger\n", stderr);
      return false;
    }
    if (!core.Resume(200))
    {
      std::fputs("FAIL: ClientCore::Resume failed\n", stderr);
      return false;
    }
    static_cast<void>(core.Poll(105));
    const auto reply_event = core.OnMessage(encode_reply(core.Id(), 1, 2, 1, 1));
    got_reply = reply_event.kind_ == vsr::ClientEventKind::Reply;

    if (!core.Request(kBody, 300))
    {
      std::fputs("FAIL: second ClientCore::Request failed\n", stderr);
      return false;
    }
    static_cast<void>(core.Poll(200));
    const auto eviction_event = core.OnMessage(encode_eviction(core.Id(), 1));
    got_evicted = eviction_event.kind_ == vsr::ClientEventKind::Evicted;

    allocations = guard.Count();
  }

  if (!got_reply || !got_evicted)
  {
    std::fputs("FAIL: ClientCore workload did not exercise reply and eviction paths\n", stderr);
    return false;
  }
  if (allocations != 0)
  {
    std::fprintf(stderr, "FAIL: ClientCore performed %llu heap allocations after construction\n",
                 static_cast<unsigned long long>(allocations));
    return false;
  }
  return true;
}

} // namespace

int main()
{
  if (!CheckReplicaNoAllocAfterOpen())
  {
    return EXIT_FAILURE;
  }
  if (!CheckClientCoreNoAllocAfterConstruct())
  {
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
