#pragma once

#include "Core.h"

#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace vdis {

// Owns the high-rate DataStream connection. Filtering happens in this worker
// thread, before the renderer samples the latest value at 50/60 Hz.
class ViconSource {
 public:
  ViconSource(std::string host, std::string rigidBody, std::size_t filterWindow);
  ~ViconSource();
  ViconSource(const ViconSource&) = delete;
  ViconSource& operator=(const ViconSource&) = delete;

  void start();
  void stop();
  [[nodiscard]] std::optional<Vec3> latestPosition() const;
  [[nodiscard]] std::string lastError() const;

 private:
  void run();
  void setError(std::string error);

  std::string host_;
  std::string rigidBody_;
  MovingAverageFilter filter_;
  std::atomic<bool> running_{false};
  std::thread worker_;
  mutable std::mutex mutex_;
  std::optional<Vec3> latest_;
  std::string error_;
};

}  // namespace vdis
