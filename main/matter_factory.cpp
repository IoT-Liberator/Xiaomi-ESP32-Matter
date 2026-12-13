#include "matter_factory.h"
#include "attestation_common.h"
#include "ble_policy.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "factory_record.h"
#include "miot_product.h"
#include "storage_map.h"
#include <app/server/CommissioningWindowManager.h>
#include <app/server/Server.h>
#include <credentials/DeviceAttestationCredsProvider.h>
#include <crypto/CHIPCryptoPAL.h>
#include <cstdio>
#include <cstring>
#include <esp_matter_providers.h>
#include <platform/CHIPDeviceLayer.h>
#include <platform/ESP32/ESP32FactoryDataProvider.h>
#include <sdkconfig.h>

static_assert(chip::Crypto::kSpake2p_VerifierSerialized_Length == FACTORY_RECORD_VERIFIER_BYTES,
              "verifier size");
static_assert(FACTORY_RECORD_SALT_BYTES >= chip::Crypto::kSpake2p_Min_PBKDF_Salt_Length &&
                  FACTORY_RECORD_SALT_BYTES <= chip::Crypto::kSpake2p_Max_PBKDF_Salt_Length,
              "salt size");
static_assert(FACTORY_RECORD_ITERATIONS >= chip::Crypto::kSpake2p_Min_PBKDF_Iterations &&
                  FACTORY_RECORD_ITERATIONS <= chip::Crypto::kSpake2p_Max_PBKDF_Iterations,
              "iteration count");

namespace {
const char *TAG = "matter_3h";

/* The instance description every unit of this image shares. */
constexpr char kVendorName[] = "Xiaomi Communications Co., Ltd.";
constexpr char kProductName[] = MIOT_PRODUCT_NAME;
constexpr char kHardwareVersionString[] = MIOT_HARDWARE_NAME;
constexpr uint16_t kHardwareVersion = 1;

/* One test attestation chain for all units, from constants of the image. The key is public:
 * main/attestation_common_data.c says what that means. */
class CommonAttestation final : public chip::Credentials::DeviceAttestationCredentialsProvider {
public:
  CHIP_ERROR GetCertificationDeclaration(chip::MutableByteSpan &out) override {
    return chip::CopySpanToMutableSpan(
        chip::ByteSpan(attestation_common_cd, attestation_common_cd_size), out);
  }
  CHIP_ERROR GetFirmwareInformation(chip::MutableByteSpan &out) override {
    out.reduce_size(0);
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR GetDeviceAttestationCert(chip::MutableByteSpan &out) override {
    return chip::CopySpanToMutableSpan(
        chip::ByteSpan(attestation_common_dac, attestation_common_dac_size), out);
  }
  CHIP_ERROR GetProductAttestationIntermediateCert(chip::MutableByteSpan &out) override {
    return chip::CopySpanToMutableSpan(
        chip::ByteSpan(attestation_common_pai, attestation_common_pai_size), out);
  }
  CHIP_ERROR SignWithDeviceAttestationKey(const chip::ByteSpan &message,
                                          chip::MutableByteSpan &out) override {
    chip::Crypto::P256ECDSASignature signature;
    chip::Crypto::P256Keypair keypair;
    VerifyOrReturnError(!message.empty() && !out.empty(), CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(out.size() >= signature.Capacity(), CHIP_ERROR_BUFFER_TOO_SMALL);
    ReturnErrorOnFailure(keypair.HazardousOperationLoadKeypairFromRaw(
        chip::ByteSpan(attestation_common_dac_private_key, attestation_common_dac_private_key_size),
        chip::ByteSpan(attestation_common_dac_public_key, attestation_common_dac_public_key_size)));
    ReturnErrorOnFailure(keypair.ECDSA_sign_msg(message.data(), message.size(), signature));
    return chip::CopySpanToMutableSpan(chip::ByteSpan{signature.ConstBytes(), signature.Length()},
                                       out);
  }
};
CommonAttestation attestation;

/* What the stack will find: the commissionable data through the provider it uses, unmodified,
 * and the attestation through the provider above. Runs inside the entropy bracket of the start
 * step, so the signature, which is the stack's first use of its generator when no record was
 * created, seeds that generator from true random numbers. */
bool self_check() {
  chip::DeviceLayer::ESP32FactoryDataProvider provider;
  uint16_t discriminator;
  uint32_t iterations;
  uint8_t storage[1024];
  chip::MutableByteSpan bytes(storage);
  size_t verifier_length;
  if (provider.GetSetupDiscriminator(discriminator) != CHIP_NO_ERROR || discriminator > 4095 ||
      provider.GetSpake2pIterationCount(iterations) != CHIP_NO_ERROR || iterations < 1000 ||
      iterations > 100000)
    return false;
  if (provider.GetSpake2pSalt(bytes) != CHIP_NO_ERROR)
    return false;
  bytes = chip::MutableByteSpan(storage);
  if (provider.GetSpake2pVerifier(bytes, verifier_length) != CHIP_NO_ERROR ||
      verifier_length != FACTORY_RECORD_VERIFIER_BYTES)
    return false;
  bytes = chip::MutableByteSpan(storage);
  if (attestation.GetDeviceAttestationCert(bytes) != CHIP_NO_ERROR)
    return false;
  bytes = chip::MutableByteSpan(storage);
  if (attestation.GetProductAttestationIntermediateCert(bytes) != CHIP_NO_ERROR)
    return false;
  bytes = chip::MutableByteSpan(storage);
  if (attestation.GetCertificationDeclaration(bytes) != CHIP_NO_ERROR)
    return false;
  const uint8_t challenge[] = "3h-factory-key-presence-check";
  bytes = chip::MutableByteSpan(storage);
  return attestation.SignWithDeviceAttestationKey(chip::ByteSpan(challenge), bytes) ==
         CHIP_NO_ERROR;
}
} // namespace

extern "C" bool factory_record_compute_verifier(uint32_t passcode, const uint8_t *salt,
                                                size_t salt_bytes, uint32_t iterations,
                                                uint8_t verifier[FACTORY_RECORD_VERIFIER_BYTES]) {
  chip::Crypto::Spake2pVerifier computed;
  chip::MutableByteSpan out(verifier, FACTORY_RECORD_VERIFIER_BYTES);
  bool ok =
      computed.Generate(iterations, chip::ByteSpan(salt, salt_bytes), passcode) == CHIP_NO_ERROR &&
      computed.Serialize(out) == CHIP_NO_ERROR && out.size() == FACTORY_RECORD_VERIFIER_BYTES;
  chip::Crypto::ClearSecretData(reinterpret_cast<uint8_t *>(&computed), sizeof(computed));
  return ok;
}

extern "C" bool matter_factory_ready() {
  if (storage_map_init_matter() != ESP_OK) {
    ESP_LOGE(TAG, "Factory record storage unusable");
    return false;
  }
  /* The serial number is the station MAC address: the unit's own, stable, and already public on
   * the network. The Xiaomi device id is not given to Matter controllers. */
  uint8_t mac[6];
  char serial[13];
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
    ESP_LOGE(TAG, "No MAC for factory record");
    return false;
  }
  snprintf(serial, sizeof(serial), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3],
           mac[4], mac[5]);
  const factory_instance_t instance = {CONFIG_DEVICE_VENDOR_ID,
                                       CONFIG_DEVICE_PRODUCT_ID,
                                       kHardwareVersion,
                                       kVendorName,
                                       kProductName,
                                       kHardwareVersionString,
                                       serial};
  factory_record_status_t status = factory_record_start(&instance, self_check);
  if (status != FACTORY_RECORD_READY && status != FACTORY_RECORD_CREATED) {
    /* The status alone: nothing of the record is ever logged. */
    ESP_LOGE(TAG, "Factory record not usable (%d)", static_cast<int>(status));
    return false;
  }
  esp_matter::set_custom_dac_provider(&attestation);
  return true;
}

extern "C" bool matter_factory_pairing_codes(matter_onboarding_t *onboarding) {
  factory_record_t record;
  if (!onboarding)
    return false;
  memset(onboarding, 0, sizeof(*onboarding));
  if (!factory_record_read(&record))
    return false;
  const onboarding_fields_t fields = {
      CONFIG_DEVICE_VENDOR_ID, CONFIG_DEVICE_PRODUCT_ID, 0,
      // Without Bluetooth LE (main/ble_policy.h) the code
      // sends a controller to the network straight away.
      static_cast<uint8_t>(ble_policy_off()
                               ? ONBOARDING_DISCOVERY_ON_NETWORK
                               : ONBOARDING_DISCOVERY_BLE | ONBOARDING_DISCOVERY_ON_NETWORK),
      record.discriminator, record.passcode};
  bool encoded =
      onboarding_qr(&fields, onboarding->qr) && onboarding_manual(&fields, onboarding->manual);
  onboarding->discriminator = record.discriminator;
  chip::Crypto::ClearSecretData(reinterpret_cast<uint8_t *>(&record), sizeof(record));
  if (!encoded)
    chip::Crypto::ClearSecretData(reinterpret_cast<uint8_t *>(onboarding), sizeof(*onboarding));
  return encoded;
}

extern "C" bool matter_factory_onboarding(matter_onboarding_t *onboarding) {
  if (!matter_factory_pairing_codes(onboarding))
    return false;
  chip::DeviceLayer::PlatformMgr().LockChipStack();
  onboarding->fabrics = chip::Server::GetInstance().GetFabricTable().FabricCount();
  chip::DeviceLayer::PlatformMgr().UnlockChipStack();
  return true;
}

extern "C" bool matter_factory_renew() {
  if (!factory_record_request_renewal())
    return false;
  chip::DeviceLayer::PlatformMgr().LockChipStack();
  auto &window = chip::Server::GetInstance().GetCommissioningWindowManager();
  if (window.IsCommissioningWindowOpen())
    window.CloseCommissioningWindow();
  chip::DeviceLayer::PlatformMgr().UnlockChipStack();
  return true;
}
