#pragma once
#include <stdint.h>
#include <string.h>

// The one-boot companion belongs to the installed release. It is never a
// candidate for a normal firmware upgrade or for an OEM restore.
namespace xdumper {
constexpr char project[] = "xdumper-matter";
inline bool version_ok(bool maintenance, uint32_t candidate, uint32_t current) {
  return maintenance ? candidate == current && current != 0 : candidate > current;
}
inline bool descriptor_ok(bool maintenance, const char project_name[32], const char version[32],
                          const char *running, const char *advertised) {
  return memchr(project_name, 0, 32) && memchr(version, 0, 32) &&
         !strcmp(project_name, maintenance ? project : running) && !strcmp(version, advertised);
}
} // namespace xdumper
