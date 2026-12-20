#pragma once

// Tracked worker threads with bounded joins. Threads that do not finish within the deadline are
// detached (they only hold shared_ptr-owned state, so detaching is safe); the process is about to
// exit or restart its network layer anyway.

#include <atomic>
#include <chrono>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <thread>

namespace mwbrt
{
    class WorkerSet
    {
    public:
        WorkerSet() = default;
        WorkerSet(const WorkerSet&) = delete;
        WorkerSet& operator=(const WorkerSet&) = delete;
        ~WorkerSet() { JoinAll(0); }

        void Spawn(std::function<void()> fn)
        {
            auto done = std::make_shared<std::atomic<bool>>(false);
            std::thread t([fn = std::move(fn), done]() {
                try
                {
                    fn();
                }
                catch (...)
                {
                }
                done->store(true);
            });
            std::scoped_lock lock(m_lock);
            m_items.push_back(Item{ std::move(t), std::move(done) });
            ReapLocked();
        }

        // Joins finished threads.
        void Reap()
        {
            std::scoped_lock lock(m_lock);
            ReapLocked();
        }

        size_t Count()
        {
            std::scoped_lock lock(m_lock);
            ReapLocked();
            return m_items.size();
        }

        // Waits until every thread finished or `totalMs` elapsed; leftovers are detached.
        void JoinAll(unsigned totalMs)
        {
            std::list<Item> items;
            {
                std::scoped_lock lock(m_lock);
                items.swap(m_items);
            }
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(totalMs);
            for (auto& item : items)
            {
                while (!item.done->load() && std::chrono::steady_clock::now() < deadline)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                if (item.done->load())
                {
                    if (item.thread.joinable())
                    {
                        item.thread.join();
                    }
                }
                else if (item.thread.joinable())
                {
                    item.thread.detach();
                }
            }
        }

    private:
        struct Item
        {
            std::thread thread;
            std::shared_ptr<std::atomic<bool>> done;
        };

        void ReapLocked()
        {
            for (auto it = m_items.begin(); it != m_items.end();)
            {
                if (it->done->load())
                {
                    if (it->thread.joinable())
                    {
                        it->thread.join();
                    }
                    it = m_items.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        std::mutex m_lock;
        std::list<Item> m_items;
    };
}
