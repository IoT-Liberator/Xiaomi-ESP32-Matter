#pragma once

namespace rvc_softap::owner {
// CHIP task only. The setup window belongs to the empty profile on boot.
// Updating the radio never writes the enrollment journal.
bool Update(bool eligible);
bool Active();
void Clear();
} // namespace rvc_softap::owner
