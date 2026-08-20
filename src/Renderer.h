#pragma once

#include "Core.h"

#include <cstddef>
#include <memory>
#include <string>

namespace vdis {

class Renderer {
 public:
  Renderer();
  ~Renderer();
  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;

  void initialize(bool windowed);
  void loadTextures(const std::vector<ReferenceFrame>& frames);
  [[nodiscard]] bool pumpMessages();
  void render(std::size_t previousIndex, std::size_t currentIndex, float blend);

  [[nodiscard]] std::string adapterDescription() const;
  [[nodiscard]] std::uint64_t estimatedTextureBytes() const noexcept;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace vdis
