#include "ota_identity.h"
#include "support/ota_identity_storage.h"
#include "image_family.h"
#include <assert.h>
#include <string.h>
int main(void) {
  ota_identity_t id = {.previous = 7000, .target = 7001,
                       .project = "airpurifier_3h_matter", .version = "0.7.1"};
  char project[32] = "airpurifier_3h_matter", version[32] = "0.7.1";
  assert(ota_identity_matches(&id, project, version));
  /* An older, correctly signed image advertised as 7001 must fail. */
  strcpy(version, "0.7.0");
  assert(!ota_identity_matches(&id, project, version));
  strcpy(id.version, version);
  assert(!ota_identity_matches(&id, project, version));
  id.target = 7000;
  assert(ota_identity_matches(&id, project, version)); // the running version, installed again
  id.previous = 7001;
  assert(!ota_identity_matches(&id, project, version));
  id.previous = 6999;
  assert(ota_identity_matches(&id, project, version));
  strcpy(project, "another_project");
  assert(!ota_identity_matches(&id, project, version));
  memset(project, 'x', sizeof(project));
  assert(!ota_identity_matches(&id, project, version));
  memset(id.version, 'x', sizeof(id.version));
  assert(!ota_identity_matches(&id, project, version));
  assert(!ota_identity_matches(NULL, project, version));
  // A maintenance companion must never enroll as the next normal Matter application.
  const char *apps[] = {"airpurifier_3h_matter", "robot_rvc_matter"};
  for (size_t i = 0; i < sizeof(apps) / sizeof(apps[0]); ++i) {
    test_storage_reset();
    strcpy(test_running.project_name, apps[i]);
    strcpy(test_running.version, "0.9.1");
    strcpy(test_candidate.project_name, "xdumper-matter");
    strcpy(test_candidate.version, "0.9.1");
    assert(!ota_identity_prepare(&test_partition, 9001, 9001));
    strcpy(test_candidate.version, "0.9.2");
    assert(!ota_identity_prepare(&test_partition, 9002, 9001));
    assert(!test_sets && !test_commits && !test_record_present);
    strcpy(test_candidate.project_name, apps[i]);
    assert(ota_identity_prepare(&test_partition, 9002, 9001));
    assert(test_commits == 1 && test_record_present);
  }
  /* An image for one purifier takes the one for all five, and that one takes no step back. */
  test_storage_reset();
  strcpy(test_running.project_name, "airpurifier_vb4_matter");
  strcpy(test_running.version, "0.9.1");
  strcpy(test_candidate.project_name, "airpurifier_matter");
  strcpy(test_candidate.version, "0.9.1");
  assert(ota_identity_prepare(&test_partition, 9001, 9001));
  strcpy(test_running.project_name, "airpurifier_matter");
  assert(ota_identity_candidate_valid());
  strcpy(test_candidate.project_name, "airpurifier_vb4_matter");
  assert(!ota_identity_prepare(&test_partition, 9001, 9001));
  assert(image_family("airpurifier_vb4_matter", "airpurifier_matter") && image_family("own", "own"));
  assert(!image_family("synthetic_stock", "airpurifier_matter"));
  test_storage_reset();
  assert(!ota_identity_prepare(NULL, 7001, 7000));
  test_desc_error = -1;
  assert(!ota_identity_prepare(&test_partition, 7001, 7000));
  test_desc_error = 0; test_candidate.magic_word = 0;
  assert(!ota_identity_prepare(&test_partition, 7001, 7000));
  test_candidate.magic_word = ESP_APP_DESC_MAGIC_WORD;
  assert(!ota_identity_prepare(&test_partition, 7001, 6999));
  strcpy(test_running.version, "invalid");
  assert(!ota_identity_prepare(&test_partition, 7001, 7000));
  test_storage_reset();
  strcpy(test_candidate.version, "0.7.0");
  assert(!ota_identity_prepare(&test_partition, 7001, 7000));
  test_storage_reset();
  test_open_error = -1;
  assert(!ota_identity_prepare(&test_partition, 7001, 7000) && test_closes == 0);
  test_open_error = 0; test_set_error = -1;
  assert(!ota_identity_prepare(&test_partition, 7001, 7000));
  assert(test_sets == 1 && test_commits == 0 && test_closes == 1 && !test_record_present);
  test_set_error = 0; test_commit_error = -1;
  assert(!ota_identity_prepare(&test_partition, 7001, 7000));
  assert(test_commits == 1 && test_closes == 2 && !test_record_present);
  test_commit_error = 0;
  assert(ota_identity_prepare(&test_partition, 7001, 7000));
  assert(test_commits == 2 && test_closes == 3 && test_record_present);
  assert(test_stored.previous == 7000 && test_stored.target == 7001);
  // After a simulated candidate reboot, use production NVS read/identity validation.
  test_running = test_candidate;
  assert(ota_identity_candidate_valid());
  test_open_error = -1; assert(!ota_identity_candidate_valid()); test_open_error = 0;
  test_get_error = -1; assert(!ota_identity_candidate_valid()); test_get_error = 0;
  test_record_size--; assert(!ota_identity_candidate_valid());
  test_record_size += 2; assert(!ota_identity_candidate_valid());
  test_record_size = sizeof(test_stored);
  test_record_present = false; assert(!ota_identity_candidate_valid()); test_record_present = true;
  strcpy(test_running.version, "0.7.0"); assert(!ota_identity_candidate_valid());
  test_running = test_candidate; strcpy(test_running.project_name, "other");
  assert(!ota_identity_candidate_valid());
}
