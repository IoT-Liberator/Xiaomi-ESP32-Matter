#pragma once
#include <stddef.h>
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "ota_identity.h"
extern esp_app_desc_t test_running, test_candidate;
extern const esp_partition_t test_partition;
extern int test_open_error, test_set_error, test_commit_error, test_get_error, test_desc_error;
extern size_t test_record_size;
extern unsigned test_closes, test_sets, test_commits;
extern bool test_record_present;
extern ota_identity_t test_stored;
void test_storage_reset(void);
