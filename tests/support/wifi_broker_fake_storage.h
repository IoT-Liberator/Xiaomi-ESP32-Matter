#pragma once
#include "wifi_broker.h"

namespace wifi_broker {
struct FakeStorage : Storage {
  Blob bytes{};
  bool present = false, fail_read = false, fail_write = false, write_on_error = false;
  size_t writes = 0;
  Result Read(Blob &blob) override {
    if (fail_read)
      return Result::StorageError;
    if (!present)
      return Result::Missing;
    blob = bytes;
    return Result::Ok;
  }
  Result Write(const Blob &blob) override {
    ++writes;
    if (!fail_write || write_on_error) {
      bytes = blob;
      present = true;
    }
    return fail_write ? Result::StorageError : Result::Ok;
  }
};
} // namespace wifi_broker
