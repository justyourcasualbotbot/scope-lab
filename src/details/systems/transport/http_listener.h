#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_HTTP_LISTENER_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_HTTP_LISTENER_H_

// The io threads and accept loop of one listener, and their orderly stop.

#include <algorithm>
#include <atomic>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <chrono>
#include <cstddef>
#include <exception>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "details/systems/transport/http_connection.h"

namespace ws::details::transport {

template <typename Protocol>
class HttpListener : public ListenerState {
 public:
  using Acceptor = typename Protocol::acceptor;
  using Socket = typename Protocol::socket;

  struct Threads {
    std::size_t io = 1U;
    std::size_t workers = 1U;
    std::size_t queue = 1U;
  };

  RefusalLog refusals;  // The accept loop's strand only.

  [[nodiscard]] boost::asio::io_context& io() noexcept { return ioc_; }

  [[nodiscard]] bool running() const noexcept {
    return running_.load(std::memory_order_acquire);
  }

  // Call before creating the acceptor of a (re)start.
  void prepare() {
    ioc_.restart();
    stopping.store(false, std::memory_order_release);
    connections.open();
  }

  // Serves a listening acceptor until stop().
  void serve(std::unique_ptr<Acceptor> acceptor, const Threads& threads,
             std::function<void(Socket)> on_socket) {
    on_socket_ = std::move(on_socket);
    acceptor_ = std::move(acceptor);
    work_guard_.emplace(boost::asio::make_work_guard(ioc_));
    dispatch_pool.start(threads.workers, threads.queue);
    running_.store(true, std::memory_order_release);
    boost::asio::post(strand_, [this]() {
      accept_next();
      report_refusals_later();
    });
    threads_.reserve(threads.io);
    for (std::size_t i = 0; i < threads.io; ++i) {
      threads_.emplace_back([this]() { run_io_context_guarded(ioc_); });
    }
  }

  // False when not running. `close_more` ends what the server keeps beside the
  // HTTP connections; by then no connection can hand anything new to it.
  bool stop(const std::function<void()>& close_more = {}) {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
      return false;
    }
    stopping.store(true, std::memory_order_release);

    boost::asio::post(strand_, [this, acceptor = acceptor_.get()]() {
      retry_timer_.cancel();
      report_timer_.cancel();
      boost::system::error_code ec;
      ec = acceptor->cancel(ec);
      ec = acceptor->close(ec);
    });

    auto live = connections.close();
    if (close_more) {
      close_more();
    }
    for (const auto& conn : live) {
      conn->force_close();
    }

    // Drain dispatch workers while the io threads still run, so any completing
    // task can post its cleanup onto the connection strands.
    dispatch_pool.stop();
    live.clear();

    work_guard_.reset();
    for (auto& t : threads_) {
      if (t.joinable()) {
        t.join();
      }
    }
    threads_.clear();
    acceptor_.reset();
    refusals.report_all();
    refused_requests->report_all();
    return true;
  }

 private:
  void accept_next() {
    if (stopping.load(std::memory_order_acquire) || !acceptor_) {
      return;
    }
    acceptor_->async_accept(
        boost::asio::make_strand(ioc_),
        boost::asio::bind_executor(
            strand_, [this](boost::system::error_code ec, Socket socket) {
              if (stopping.load(std::memory_order_acquire)) {
                ec = socket.close(ec);
                return;
              }
              if (!ec) {
                hand_on(std::move(socket));
              }
              if (stopping.load(std::memory_order_acquire) ||
                  ec == boost::asio::error::operation_aborted) {
                return;
              }
              if (ec && ec != boost::asio::error::connection_aborted) {
                retry_accept();
                return;
              }
              accept_next();
            }));
  }

  // A connection that cannot be set up is dropped; accepting goes on.
  void hand_on(Socket socket) {
    try {
      on_socket_(std::move(socket));
    } catch (const std::exception& ex) {
      std::cerr << "[transport] could not serve a new connection: " << ex.what()
                << '\n';
    }
  }

  // Writes out held-back refusals even when no further one comes.
  void report_refusals_later() {
    report_timer_.expires_after(std::min<std::chrono::milliseconds>(
        refusals.interval(), RefusedRequestLog::kWindow));
    report_timer_.async_wait(boost::asio::bind_executor(
        strand_, [this](boost::system::error_code ec) {
          if (ec || stopping.load(std::memory_order_acquire)) {
            return;
          }
          refusals.report_held(RefusalLog::Clock::now());
          refused_requests->report_left_out();
          report_refusals_later();
        }));
  }

  void retry_accept() {
    retry_timer_.expires_after(kAcceptRetryDelay);
    retry_timer_.async_wait(boost::asio::bind_executor(
        strand_, [this](boost::system::error_code ec) {
          if (!ec) {
            accept_next();
          }
        }));
  }

  boost::asio::io_context ioc_;
  std::optional<
      boost::asio::executor_work_guard<boost::asio::io_context::executor_type>>
      work_guard_;
  boost::asio::strand<boost::asio::io_context::executor_type> strand_{
      boost::asio::make_strand(ioc_)};
  boost::asio::steady_timer retry_timer_{ioc_};
  boost::asio::steady_timer report_timer_{ioc_};
  std::unique_ptr<Acceptor> acceptor_;
  std::function<void(Socket)> on_socket_;
  std::vector<std::thread> threads_;
  std::atomic<bool> running_{false};
};

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_HTTP_LISTENER_H_
