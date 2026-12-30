#include "FirmwareImage.hpp"
#include <esp_app_format.h>
#include <esp_ota_ops.h>

namespace krax::firmware {

static_assert(kDescriptorOffset == sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t)
              + sizeof(esp_app_desc_t), "ESP application descriptor layout changed");
static_assert(kElfOffset == sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t)
              + offsetof(esp_app_desc_t, app_elf_sha256), "ESP application identity moved");

// sendHello reads this symbol directly, keeping the descriptor live during
// linker garbage collection. Its binary position is also checked after build.
__attribute__((section(".rodata_custom_desc"), aligned(4), used))
const Descriptor descriptor = identity();

} // namespace krax::firmware
