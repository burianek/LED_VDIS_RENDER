#include "Core.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void expect(bool condition, const std::string& message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}
void testNearestFrame() {
  const std::vector<vdis::ReferenceFrame> frames = {
      {"a.png", {}, {0, 0, 0}},
      {"b.png", {}, {100, 0, 0}},
      {"c.png", {}, {0, 100, 0}},
  };
  expect(vdis::nearestFrameIndex(frames, {80, 5, 0}) == 1,
         "Nearest-frame selection failed.");
  expect(vdis::nearestFrameIndex(frames, {0, 90, 0}) == 2,
         "Nearest-frame selection failed on Y axis.");
}

void testMovingAverage() {
  vdis::MovingAverageFilter filter(3);
  auto value = filter.push({3, 6, 9});
  expect(value.x == 3 && value.y == 6 && value.z == 9,
         "First filter sample is incorrect.");
  value = filter.push({6, 9, 12});
  expect(value.x == 4.5 && value.y == 7.5 && value.z == 10.5,
         "Two-sample filter average is incorrect.");
  filter.push({9, 12, 15});
  value = filter.push({12, 15, 18});
  expect(value.x == 9 && value.y == 12 && value.z == 15,
         "Moving window did not discard its oldest sample.");
}

void testPositionFile() {
  const auto root = std::filesystem::temp_directory_path() / "led-vdis-core-tests";
  std::filesystem::create_directories(root);
  const auto imageDirectory = root / "images";
  std::filesystem::create_directories(imageDirectory);
  {
    std::ofstream(imageDirectory / "capture 0001.jpg") << "test";
    std::ofstream(imageDirectory / "capture_0002.png") << "test";
    std::ofstream positions(root / "positions.txt");
    positions << "# filename X Y Z\n";
    positions << "\"capture 0001.jpg\" 1.5 -2 3\n";
    positions << "capture_0002.png; 4; 5; 6\n";
  }
  const auto frames = vdis::loadReferenceFrames(imageDirectory, root / "positions.txt");
  expect(frames.size() == 2, "Position parser returned the wrong record count.");
  expect(frames[0].filenameUtf8 == "capture 0001.jpg" &&
             std::abs(frames[0].position.x - 1.5) < 1e-12,
         "Quoted filename or coordinate parsing failed.");
  expect(frames[1].position.z == 6, "Semicolon parsing failed.");
  std::filesystem::remove_all(root);
}

}  // namespace

int main() {
  try {
    testNearestFrame();
    testMovingAverage();
    testPositionFile();
    std::cout << "All LED VDIS core tests passed.\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Test failure: " << error.what() << '\n';
    return 1;
  }
}
