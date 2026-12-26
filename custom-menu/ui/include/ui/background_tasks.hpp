#pragma once

#include <functional>
#include <memory>
#include <utility>
#include <mutex>
#include <sys/syscall.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "apps/app_api.hpp"

namespace ui {

/**
 * Runs blocking work on background threads, delivering the results on the UI thread.
 *
 * Neither Clay nor the app API can be used from the background threads: use `context::post` instead.
 */
class background_tasks {
  using message_t = std::function<void()>;

  struct mailbox {
    std::mutex mutex;
    std::vector<message_t> messages;
    bool closed = false;
  };

  static constexpr uint32_t POLL_INTERVAL_MS = 50;

  app_api_t controller_api = nullptr;
  std::shared_ptr<mailbox> box;
  uint32_t timer_id = 0;

  void deliver() {
    const auto current = box;
    std::vector<message_t> messages;
    {
      std::scoped_lock lock(current->mutex);
      messages.swap(current->messages);
    }
    for (const auto &message : messages) {
      if (box != current)
        return; // stopped by the previous message
      message();
    }
  }

public:
  /**
   * Given to the background work to communicate with the UI. It can be freely copied.
   */
  class context {
    std::shared_ptr<mailbox> box;

  public:
    explicit context(std::shared_ptr<mailbox> box) : box(std::move(box)) {}

    /**
     * Run a function on the UI thread. It is discarded if the tasks are stopped in the meantime.
     */
    void post(message_t &&message) const {
      std::scoped_lock lock(box->mutex);
      if (!box->closed)
        box->messages.push_back(std::move(message));
    }

    /**
     * Whether the tasks were stopped, meaning that the work should return as soon as possible.
     */
    [[nodiscard]] bool stopped() const {
      std::scoped_lock lock(box->mutex);
      return box->closed;
    }
  };

  explicit background_tasks(const app_api_t controller_api) : controller_api(controller_api) {}
  ~background_tasks() { stop(); }

  background_tasks(const background_tasks &) = delete;
  background_tasks &operator=(const background_tasks &) = delete;

  /**
   * Run some work on a new thread, as root. The thread may outlive the app: it must not access the app's data.
   */
  void run(std::function<void(const context &)> &&work) {
    if (!box) {
      box = std::make_shared<mailbox>();
      timer_id = controller_api->schedule_timer(POLL_INTERVAL_MS, true, [this] { deliver(); });
    }
    std::thread([work = std::move(work), ctx = context(box)] {
#ifdef __ANDROID__
      // The oled process is unprivileged, but the custom menu keeps root as the saved user. Unlike with glibc, the raw
      // system calls only affect the current thread, so the rest of the process remains unprivileged.
      syscall(__NR_setresgid32, 0, 0, 0);
      syscall(__NR_setresuid32, 0, 0, 0);
#endif
      work(ctx);
    }).detach();
  }

  /**
   * Discard all pending messages and ask the running work to stop, without waiting for it.
   */
  void stop() {
    if (!box)
      return;
    {
      std::scoped_lock lock(box->mutex);
      box->closed = true;
      box->messages.clear();
    }
    box.reset();
    controller_api->cancel_timer(timer_id);
  }
};

} // namespace ui
