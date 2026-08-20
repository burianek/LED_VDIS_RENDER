#include "Core.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

namespace vdis {
namespace {

std::string lowerAscii(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return value;
}

bool supportedImageExtension(const std::filesystem::path& path) {
  const auto extension = lowerAscii(path.extension().string());
  return extension == ".jpg" || extension == ".jpeg" || extension == ".png";
}

std::string trim(std::string value) {
  const auto first = value.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) {
    return {};
  }
  const auto last = value.find_last_not_of(" \t\r\n");
  return value.substr(first, last - first + 1);
}

}  // namespace

Vec3& Vec3::operator+=(const Vec3& other) noexcept {
  x += other.x;
  y += other.y;
  z += other.z;
  return *this;
}

Vec3& Vec3::operator-=(const Vec3& other) noexcept {
  x -= other.x;
  y -= other.y;
  z -= other.z;
  return *this;
}

Vec3 operator+(Vec3 lhs, const Vec3& rhs) noexcept { return lhs += rhs; }
Vec3 operator-(Vec3 lhs, const Vec3& rhs) noexcept { return lhs -= rhs; }

Vec3 operator/(Vec3 value, const double divisor) {
  if (divisor == 0.0) {
    throw std::invalid_argument("Cannot divide a Vec3 by zero.");
  }
  value.x /= divisor;
  value.y /= divisor;
  value.z /= divisor;
  return value;
}

double distanceSquared(const Vec3& lhs, const Vec3& rhs) noexcept {
  const auto delta = lhs - rhs;
  return delta.x * delta.x + delta.y * delta.y + delta.z * delta.z;
}

std::vector<ReferenceFrame> loadReferenceFrames(
    const std::filesystem::path& imageDirectory,
    const std::filesystem::path& positionFile) {
  if (!std::filesystem::is_directory(imageDirectory)) {
    throw std::runtime_error("Image directory does not exist: " + imageDirectory.string());
  }
  if (!std::filesystem::is_regular_file(positionFile)) {
    throw std::runtime_error("Position file does not exist: " + positionFile.string());
  }

  std::ifstream input(positionFile);
  if (!input) {
    throw std::runtime_error("Cannot open position file: " + positionFile.string());
  }
  input.imbue(std::locale::classic());

  std::vector<ReferenceFrame> frames;
  std::unordered_set<std::string> filenames;
  std::string line;
  std::size_t lineNumber = 0;
  while (std::getline(input, line)) {
    ++lineNumber;
    const auto comment = line.find('#');
    if (comment != std::string::npos) {
      line.erase(comment);
    }
    std::replace(line.begin(), line.end(), ';', ' ');
    line = trim(std::move(line));
    if (line.empty()) {
      continue;
    }

    std::istringstream row(line);
    row.imbue(std::locale::classic());
    std::string filename;
    Vec3 position;
    if (!(row >> std::quoted(filename) >> position.x >> position.y >> position.z)) {
      throw std::runtime_error("Invalid position record at line " +
                               std::to_string(lineNumber) + ": " + line);
    }
    std::string unexpected;
    if (row >> unexpected) {
      throw std::runtime_error("Unexpected data at line " +
                               std::to_string(lineNumber) + ": " + unexpected);
    }
    if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
        !std::isfinite(position.z)) {
      throw std::runtime_error("Non-finite coordinate at line " +
                               std::to_string(lineNumber));
    }

    const auto* utf8Begin = reinterpret_cast<const char8_t*>(filename.data());
    const std::u8string utf8Filename(utf8Begin, utf8Begin + filename.size());
    const std::filesystem::path imagePath = imageDirectory / std::filesystem::path(utf8Filename);
    if (!supportedImageExtension(imagePath)) {
      throw std::runtime_error("Unsupported image format at line " +
                               std::to_string(lineNumber) + ": " + filename);
    }
    if (!std::filesystem::is_regular_file(imagePath)) {
      throw std::runtime_error("Image listed at line " + std::to_string(lineNumber) +
                               " does not exist: " + imagePath.string());
    }
    const auto duplicateKey = lowerAscii(filename);
    if (!filenames.insert(duplicateKey).second) {
      throw std::runtime_error("Duplicate image filename at line " +
                               std::to_string(lineNumber) + ": " + filename);
    }
    frames.push_back({filename, imagePath, position});
  }

  if (frames.empty()) {
    throw std::runtime_error("Position file contains no image records.");
  }
  return frames;
}

std::size_t nearestFrameIndex(
    const std::vector<ReferenceFrame>& frames,
    const Vec3& position) {
  if (frames.empty()) {
    throw std::invalid_argument("Cannot search an empty reference frame list.");
  }
  std::size_t bestIndex = 0;
  double bestDistance = std::numeric_limits<double>::infinity();
  for (std::size_t index = 0; index < frames.size(); ++index) {
    const double candidate = distanceSquared(frames[index].position, position);
    if (candidate < bestDistance) {
      bestDistance = candidate;
      bestIndex = index;
    }
  }
  return bestIndex;
}

MovingAverageFilter::MovingAverageFilter(const std::size_t windowSize)
    : windowSize_(windowSize) {
  if (windowSize_ == 0) {
    throw std::invalid_argument("Filter window must be at least one frame.");
  }
}

Vec3 MovingAverageFilter::push(const Vec3& sample) {
  samples_.push_back(sample);
  sum_ += sample;
  if (samples_.size() > windowSize_) {
    sum_ -= samples_.front();
    samples_.pop_front();
  }
  return sum_ / static_cast<double>(samples_.size());
}

void MovingAverageFilter::reset() {
  samples_.clear();
  sum_ = {};
}

std::string formatBytes(const std::uint64_t bytes) {
  constexpr double kKib = 1024.0;
  constexpr double kMib = kKib * 1024.0;
  constexpr double kGib = kMib * 1024.0;
  std::ostringstream output;
  output << std::fixed << std::setprecision(1);
  if (bytes >= static_cast<std::uint64_t>(kGib)) {
    output << static_cast<double>(bytes) / kGib << " GiB";
  } else if (bytes >= static_cast<std::uint64_t>(kMib)) {
    output << static_cast<double>(bytes) / kMib << " MiB";
  } else if (bytes >= static_cast<std::uint64_t>(kKib)) {
    output << static_cast<double>(bytes) / kKib << " KiB";
  } else {
    output << bytes << " B";
  }
  return output.str();
}

}  // namespace vdis
