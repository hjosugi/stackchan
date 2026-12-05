#pragma once
#include <ArduinoJson.h>
#include <esp_heap_caps.h>

namespace {
// Keep variable-size JSON pools out of the internal RAM needed by Wi-Fi/BLE.
// Each document owns its pool; the allocator is stateless and safe across tasks.
class ScvJsonAllocator : public ArduinoJson::Allocator {
 public:
  void* allocate(size_t size) override {
    void* pointer = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return pointer ? pointer : heap_caps_malloc(size, MALLOC_CAP_8BIT);
  }
  void deallocate(void* pointer) override { heap_caps_free(pointer); }
  void* reallocate(void* pointer, size_t size) override {
    if (!size) {
      heap_caps_free(pointer);
      return nullptr;
    }
    void* replacement = heap_caps_realloc(pointer, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return replacement ? replacement : heap_caps_realloc(pointer, size, MALLOC_CAP_8BIT);
  }
};
ScvJsonAllocator scvJsonAllocator;
class ScvJsonDocument : public ArduinoJson::JsonDocument {
 public:
  ScvJsonDocument() : ArduinoJson::JsonDocument(&scvJsonAllocator) {}
};
}  // namespace
