#pragma once
/* The composition a client must see on endpoints 6 to 12 (docs/AUTO_CURVE.md, "Safe mode"): the
 * device type, the server clusters, and in each cluster its exact FeatureMap, the attributes and
 * the accepted commands it must have. matter_autocurve.cpp creates the endpoints with these
 * device types, and matter_autocurve_check.cpp holds what the data model provider shows to the
 * table after esp_matter::start. tests/autocurve_composition_test.py derives the table from the
 * data model of the pinned CHIP (Matter 1.6): keep the layout of each line, the test reads it. */
#include <cstdint>

namespace matter_autocurve {
constexpr uint32_t kEnd = 0xFFFFFFFFu;

struct DeviceType {
  uint32_t id;
  uint8_t revision;
};

struct Cluster {
  uint32_t id;
  uint32_t features;      // the FeatureMap a client reads
  uint32_t attributes[8]; // besides the global ones, ended by kEnd
  uint32_t commands[12];  // accepted, ended by kEnd
};

// clang-format off
constexpr DeviceType kSelectorDevice = {0x0027, 1}; // Mode Select
constexpr DeviceType kSwitchDevice = {0x010A, 4};   // On/Off Plug-in Unit

// Descriptor with TagList, Mode Select without OnOff dependency.
constexpr Cluster kSelectorClusters[] = {
    {0x001D, 0x1, {0x0000, 0x0001, 0x0002, 0x0003, 0x0004, kEnd}, {kEnd}},
    {0x0050, 0x0, {0x0000, 0x0001, 0x0002, 0x0003, kEnd}, {0x00, kEnd}},
};

// Descriptor with TagList, Identify, Groups (GroupNames, set by the server), Scenes Management,
// On/Off with Lighting.
constexpr Cluster kSwitchClusters[] = {
    {0x001D, 0x1, {0x0000, 0x0001, 0x0002, 0x0003, 0x0004, kEnd}, {kEnd}},
    {0x0003, 0x0, {0x0000, 0x0001, kEnd}, {0x00, 0x40, kEnd}},
    {0x0004, 0x1, {0x0000, kEnd}, {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, kEnd}},
    {0x0062, 0x0, {0x0001, 0x0002, kEnd}, {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x40, kEnd}},
    {0x0006, 0x1, {0x0000, 0x4000, 0x4001, 0x4002, 0x4003, kEnd}, {0x00, 0x01, 0x02, 0x40, 0x41, 0x42, kEnd}},
};
// clang-format on
} // namespace matter_autocurve
