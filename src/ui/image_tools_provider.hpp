#pragma once
// The two services behind Plugins > Companions' built-in image tools: one dialog
// (openai_images_dialog.hpp) serves both, with a client per service (openai_images.hpp,
// gemini_images.hpp).
#include <cstdint>

namespace patchy::ui {

enum class ImageToolsProvider : std::uint8_t { OpenAi, Gemini };

}  // namespace patchy::ui
