#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace vdis {

struct Vec3 {
  double x{};
  double y{};
  double z{};

  Vec3& operator+=(const Vec3& other) noexcept;
  Vec3& operator-=(const Vec3& other) noexcept;
};

Vec3 operator+(Vec3 lhs, const Vec3& rhs) noexcept;
Vec3 operator-(Vec3 lhs, const Vec3& rhs) noexcept;
Vec3 operator/(Vec3 value, double divisor);
double distanceSquared(const Vec3& lhs, const Vec3& rhs) noexcept;

struct ReferenceFrame {
  std::string filenameUtf8;
  std::filesystem::path path;
  Vec3 position;
};

// Loads and validates "filename X Y Z" records. Semicolons may be used as
// separators and a filename containing spaces may be quoted.
std::vector<ReferenceFrame> loadReferenceFrames(
    const std::filesystem::path& imageDirectory,
    const std::filesystem::path& positionFile);

// A linear search is deliberate here: for hundreds of frames it is faster to
// build, cache-friendly, and insignificant beside a 50/60 Hz GPU presentation.
std::size_t nearestFrameIndex(
    const std::vector<ReferenceFrame>& frames,
    const Vec3& position);

class MovingAverageFilter {
 public:
  explicit MovingAverageFilter(std::size_t windowSize);

  Vec3 push(const Vec3& sample);
  void reset();
  [[nodiscard]] std::size_t size() const noexcept { return samples_.size(); }
  [[nodiscard]] std::size_t capacity() const noexcept { return windowSize_; }

 private:
  std::size_t windowSize_;
  std::deque<Vec3> samples_;
  Vec3 sum_{};
};

std::string formatBytes(std::uint64_t bytes);

}  // namespace vdis
