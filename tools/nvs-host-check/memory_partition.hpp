// A partition held in memory with NOR flash semantics, and the two platform functions the NVS
// sources of ESP-IDF need on the host. Shared by the programs of tools/nvs-host-check.sh; each
// is a single translation unit.
#pragma once
#include "nvs_storage.hpp"
#include <cstring>
#include <vector>

extern "C" uint32_t esp_partition_get_main_flash_sector_size(void) { return 4096; }

extern "C" uint32_t esp_rom_crc32_le(uint32_t crc, uint8_t const *buf, uint32_t len) {
  crc = ~crc;
  for (uint32_t i = 0; i < len; ++i) {
    crc ^= buf[i];
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

namespace {
// NOR flash semantics: a write can only clear bits, an erase sets a whole sector.
class MemoryPartition : public nvs::Partition {
public:
  explicit MemoryPartition(size_t pages) : mData(pages * 4096, 0xff) {}
  const char *get_partition_name() override { return "host"; }
  esp_err_t read_raw(size_t offset, void *dst, size_t size) override { return read(offset, dst, size); }
  esp_err_t read(size_t offset, void *dst, size_t size) override {
    if (offset + size > mData.size())
      return ESP_ERR_INVALID_SIZE;
    memcpy(dst, &mData[offset], size);
    return ESP_OK;
  }
  esp_err_t write_raw(size_t offset, const void *src, size_t size) override {
    return write(offset, src, size);
  }
  esp_err_t write(size_t offset, const void *src, size_t size) override {
    if (offset + size > mData.size())
      return ESP_ERR_INVALID_SIZE;
    size_t done = Powered(size);
    for (size_t i = 0; i < done; ++i)
      mData[offset + i] &= static_cast<const uint8_t *>(src)[i];
    return done == size ? ESP_OK : ESP_ERR_FLASH_OP_FAIL;
  }
  esp_err_t erase_range(size_t offset, size_t size) override {
    if (offset % 4096 || size % 4096 || offset + size > mData.size())
      return ESP_ERR_INVALID_SIZE;
    size_t done = Powered(size);
    memset(&mData[offset], 0xff, done);
    if (done != size)
      return ESP_ERR_FLASH_OP_FAIL;
    ++mErases;
    return ESP_OK;
  }
  uint32_t get_address() override { return 0; }
  uint32_t get_size() override { return static_cast<uint32_t>(mData.size()); }
  bool get_readonly() override { return false; }
  size_t PagesInUse() const {
    size_t used = 0;
    for (size_t page = 0; page < mData.size() / 4096; ++page) {
      uint32_t state;
      memcpy(&state, &mData[page * 4096], sizeof(state));
      used += state != 0xffffffffu;
    }
    return used;
  }
  size_t mErases = 0;
  // Power loss: the operation numbered mCutAt (writes and erases, counted from 1) fails, and
  // every later one fails without effect. 0: never. The operation itself is carried out for
  // half of its bytes (power lost during it), or with mCutClean not at all (lost just before).
  size_t mOperations = 0, mCutAt = 0;
  bool mCutClean = false;

private:
  size_t Powered(size_t size) {
    ++mOperations;
    if (!mCutAt || mOperations < mCutAt)
      return size;
    return mOperations == mCutAt && !mCutClean ? size / 2 : 0;
  }
  std::vector<uint8_t> mData;
};
} // namespace
