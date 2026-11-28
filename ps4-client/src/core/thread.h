// std::thread replacement with an explicit stack size (console default stacks are small) and no TLS use.
#pragma once
#include <pthread.h>

#include <functional>
#include <memory>

namespace op {

class Thread {
public:
    Thread() = default;
    template <class F> explicit Thread(F f, size_t stackBytes = 1u << 20) {
        auto* fn = new std::function<void()>(std::move(f));
        pthread_attr_t attr; pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, stackBytes);
        if (pthread_create(&t_, &attr, &Thread::Entry, fn) == 0) joinable_ = true; else delete fn;
        pthread_attr_destroy(&attr);
    }
    Thread(Thread&& o) noexcept : t_(o.t_), joinable_(o.joinable_) { o.joinable_ = false; }
    Thread& operator=(Thread&& o) noexcept { if (this != &o) { if (joinable_) pthread_join(t_, nullptr); t_ = o.t_; joinable_ = o.joinable_; o.joinable_ = false; } return *this; }
    Thread(const Thread&) = delete;
    Thread& operator=(const Thread&) = delete;
    ~Thread() { if (joinable_) pthread_join(t_, nullptr); }
    bool joinable() const { return joinable_; }
    void join() { if (joinable_) { pthread_join(t_, nullptr); joinable_ = false; } }
private:
    static void* Entry(void* arg) { std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()>*>(arg)); (*f)(); return nullptr; }
    pthread_t t_{};
    bool joinable_ = false;
};

}  // namespace op
