#pragma once
// The log's lines on their way to the card (runtime/switch/log_switch.cpp,
// MW2_LOG_QUEUE): a ring of bytes in memory between the threads that log and
// the one thread that writes the log out.
//
// One side puts at a time and one side takes at a time, and they need not be
// the same thread from one call to the next: on the Switch whoever holds
// stderr's lock puts (stdio writes under that lock), and the log's writer or a
// write at the end that cannot wait for it takes (under a lock of the log's
// own). Neither side ever waits for the other: a put that does not fit is left
// out whole and counted, never cut, and never waits for room -- the thread that
// logged may be the audio mixer in the middle of its callback.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace mw2log
{
    class Queue
    {
    public:
        Queue(char* storage, size_t size) : data_(storage), size_(size) {}
        Queue(const Queue&) = delete;
        Queue& operator=(const Queue&) = delete;

        // All of the bytes, or none of them when they do not fit in what is
        // free: false then, and counted (Dropped).
        bool Put(const char* bytes, size_t length)
        {
            const uint64_t head = head_.load(std::memory_order_relaxed);
            const uint64_t tail = tail_.load(std::memory_order_acquire);
            if (length > size_ - size_t(head - tail))
            {
                droppedWrites_.fetch_add(1, std::memory_order_relaxed);
                droppedBytes_.fetch_add(length, std::memory_order_relaxed);
                return false;
            }
            const size_t at = size_t(head % size_);
            const size_t first = std::min(length, size_ - at);
            std::memcpy(data_ + at, bytes, first);
            std::memcpy(data_, bytes + first, length - first);
            head_.store(head + length, std::memory_order_release);
            return true;
        }

        // What is held, `most` bytes at most, handed in order to
        // `write(const char* bytes, size_t length)` -- one piece, or two where
        // the ring wraps -- and only then let go of, so that a put cannot
        // overwrite what `write` is still reading. Returns the bytes taken.
        template <typename Write>
        size_t Take(Write&& write, size_t most = SIZE_MAX)
        {
            uint64_t tail = tail_.load(std::memory_order_relaxed);
            const uint64_t head = head_.load(std::memory_order_acquire);
            size_t taken = 0;
            while (tail < head && taken < most)
            {
                const size_t at = size_t(tail % size_);
                const size_t piece = size_t(std::min<uint64_t>(
                    { head - tail, uint64_t(size_ - at), uint64_t(most - taken) }));
                write(static_cast<const char*>(data_ + at), piece);
                tail += piece;
                taken += piece;
                tail_.store(tail, std::memory_order_release);
            }
            return taken;
        }

        size_t Held() const
        {
            return size_t(head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire));
        }
        size_t Size() const { return size_; }

        // The puts left out since the last call and their bytes.
        void Dropped(uint64_t& writes, uint64_t& bytes)
        {
            writes = droppedWrites_.exchange(0, std::memory_order_relaxed);
            bytes = droppedBytes_.exchange(0, std::memory_order_relaxed);
        }

    private:
        char* const data_;
        const size_t size_;
        // Bytes ever put and ever taken: the ring's places are these modulo
        // its size, and their difference is what it holds.
        std::atomic<uint64_t> head_{ 0 }, tail_{ 0 };
        std::atomic<uint64_t> droppedWrites_{ 0 }, droppedBytes_{ 0 };
    };
}
