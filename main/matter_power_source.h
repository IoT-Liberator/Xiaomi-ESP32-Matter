#pragma once

#include <app/AttributeAccessInterfaceRegistry.h>
#include <clusters/PowerSource/Metadata.h>
#include <esp_matter.h>

namespace matter_power_source {
namespace Power = chip::app::Clusters::PowerSource;

// A single fixed mains supply serves the entire node. The SDK's list attributes
// are managed internally, so encode the empty node-wide EndpointList explicitly.
class Endpoints final : public chip::app::AttributeAccessInterface {
public:
  Endpoints() : AttributeAccessInterface(chip::MakeOptional(chip::kRootEndpointId), Power::Id) {}
  CHIP_ERROR Read(const chip::app::ConcreteReadAttributePath &path,
                  chip::app::AttributeValueEncoder &encoder) override {
    if (path.mAttributeId == Power::Attributes::EndpointList::Id)
      return encoder.EncodeEmptyList();
    return CHIP_NO_ERROR; // Delegate scalar reads to the ESP-Matter attribute store.
  }
};

inline Endpoints endpoints;

inline bool create(esp_matter::node_t *node) {
  using namespace esp_matter;
  namespace Attr = Power::Attributes;
  auto *root = endpoint::get(node, chip::kRootEndpointId);
  auto *supply = cluster::create(root, Power::Id, CLUSTER_FLAG_SERVER);
  char description[] = "Mains";
  return supply && cluster::global::attribute::create_cluster_revision(supply, Power::kRevision) &&
         cluster::global::attribute::create_feature_map(
             supply, static_cast<uint32_t>(Power::Feature::kWired)) &&
         attribute::create(
             supply, Attr::Status::Id, ATTRIBUTE_FLAG_NONE,
             esp_matter_enum8(static_cast<uint8_t>(Power::PowerSourceStatusEnum::kActive))) &&
         attribute::create(supply, Attr::Order::Id, ATTRIBUTE_FLAG_NONE, esp_matter_uint8(0)) &&
         attribute::create(supply, Attr::Description::Id, ATTRIBUTE_FLAG_NONE,
                           esp_matter_char_str(description, sizeof(description) - 1),
                           sizeof(description) - 1) &&
         attribute::create(
             supply, Attr::WiredCurrentType::Id, ATTRIBUTE_FLAG_NONE,
             esp_matter_enum8(static_cast<uint8_t>(Power::WiredCurrentTypeEnum::kAc))) &&
         attribute::create(supply, Attr::EndpointList::Id, ATTRIBUTE_FLAG_MANAGED_INTERNALLY,
                           esp_matter_array(nullptr, 0, 0)) &&
         chip::app::AttributeAccessInterfaceRegistry::Instance().Register(&endpoints);
}
} // namespace matter_power_source
