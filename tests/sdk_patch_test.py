"""Run the production patch installer against an isolated synthetic SDK repository."""
import difflib
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class SdkPatchTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='3h-patch-fixture-')
        self.addCleanup(self.temp.cleanup)
        root = Path(self.temp.name)
        self.repo = root / 'project'
        self.sdk = root / 'sdk' / 'connectedhomeip' / 'connectedhomeip'
        self.sdk.mkdir(parents=True)
        (self.repo / 'tools/sdk-patches').mkdir(parents=True)
        script = Path(__file__).resolve().parents[1] / 'tools/apply-sdk-patches.py'
        shutil.copy2(script, self.repo / 'tools/apply-sdk-patches.py')
        self.git('init', '-q')
        (self.sdk / 'source.cpp').write_text('old\n')
        self.git('add', 'source.cpp')
        self.git('-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid',
                 'commit', '-qm', 'synthetic SDK')
        head = self.git('rev-parse', 'HEAD').strip()
        (self.repo / 'sdk-versions.json').write_text(json.dumps({'connectedhomeip': {'commit': head}}))
        changes = [('source.cpp', 'old\n', 'new\n'), ('hook.h', '', 'synthetic header\n')]
        entries = []
        patch = ''
        for path, old, new in changes:
            entries.append({'path': path,
                            'before_sha256': hashlib.sha256(old.encode()).hexdigest() if old else None,
                            'after_sha256': hashlib.sha256(new.encode()).hexdigest()})
            patch += ''.join(difflib.unified_diff(old.splitlines(True), new.splitlines(True),
                             fromfile='a/' + path if old else '/dev/null', tofile='b/' + path))
        (self.repo / 'sdk-patches.json').write_text(json.dumps({'connectedhomeip': entries}))
        (self.repo / 'tools/sdk-patches/wifi-broker.patch').write_text(patch)

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.sdk), *args], text=True)

    def run_installer(self):
        env = dict(os.environ, ESP_MATTER_PATH=str(self.sdk.parent.parent))
        return subprocess.run(['python3', str(self.repo / 'tools/apply-sdk-patches.py')],
                              env=env, capture_output=True, text=True)

    def test_apply_and_idempotent_readback(self):
        self.assertEqual(self.run_installer().returncode, 0)
        self.assertEqual((self.sdk / 'source.cpp').read_text(), 'new\n')
        self.assertEqual((self.sdk / 'hook.h').read_text(), 'synthetic header\n')
        self.assertEqual(self.run_installer().returncode, 0)

    def test_unknown_edit_is_preserved(self):
        (self.sdk / 'source.cpp').write_text('user edit\n')
        self.assertNotEqual(self.run_installer().returncode, 0)
        self.assertEqual((self.sdk / 'source.cpp').read_text(), 'user edit\n')
        self.assertFalse((self.sdk / 'hook.h').exists())

    def test_partial_patch_is_rejected(self):
        (self.sdk / 'source.cpp').write_text('new\n')
        self.assertNotEqual(self.run_installer().returncode, 0)
        self.assertFalse((self.sdk / 'hook.h').exists())

    def test_different_commit_is_rejected(self):
        self.git('-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid',
                 'commit', '--allow-empty', '-qm', 'different SDK')
        self.assertNotEqual(self.run_installer().returncode, 0)
        self.assertEqual((self.sdk / 'source.cpp').read_text(), 'old\n')



class TwoCheckoutPatchTest(unittest.TestCase):
    """The installer with a patch for each of two SDK checkouts, one nested in the other."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='3h-patch-fixture-')
        self.addCleanup(self.temp.cleanup)
        root = Path(self.temp.name)
        self.repo = root / 'project'
        self.matter = root / 'sdk'
        self.chip = self.matter / 'connectedhomeip' / 'connectedhomeip'
        self.chip.mkdir(parents=True)
        (self.repo / 'tools/sdk-patches').mkdir(parents=True)
        script = Path(__file__).resolve().parents[1] / 'tools/apply-sdk-patches.py'
        shutil.copy2(script, self.repo / 'tools/apply-sdk-patches.py')
        versions, patches = {}, {}
        # esp_matter has two patches, each of its own file.
        for name, checkout, files in (
                ('connectedhomeip', self.chip, (('wifi-broker.patch', 'source.cpp'),)),
                ('esp_matter', self.matter, (('unused-clusters.patch', 'source.cpp'),
                                             ('start-result.patch', 'core.cpp')))):
            self.git(checkout, 'init', '-q')
            patches[name] = []
            for patch, path in files:
                old, new = 'old ' + name + '\n', 'new ' + name + '\n'
                (checkout / path).write_text(old)
                self.git(checkout, 'add', path)
                patches[name].append({'path': path,
                                      'before_sha256': hashlib.sha256(old.encode()).hexdigest(),
                                      'after_sha256': hashlib.sha256(new.encode()).hexdigest()})
                (self.repo / 'tools/sdk-patches' / patch).write_text(''.join(difflib.unified_diff(
                    [old], [new], fromfile='a/' + path, tofile='b/' + path)))
            self.git(checkout, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid',
                     'commit', '-qm', 'synthetic SDK')
            versions[name] = {'commit': self.git(checkout, 'rev-parse', 'HEAD').strip()}
        (self.repo / 'sdk-versions.json').write_text(json.dumps(versions))
        (self.repo / 'sdk-patches.json').write_text(json.dumps(patches))

    @staticmethod
    def git(checkout, *args):
        return subprocess.check_output(['git', '-C', str(checkout), *args], text=True)

    def run_installer(self):
        env = dict(os.environ, ESP_MATTER_PATH=str(self.matter))
        return subprocess.run(['python3', str(self.repo / 'tools/apply-sdk-patches.py')],
                              env=env, capture_output=True, text=True)

    def sources(self):
        return (self.chip / 'source.cpp').read_text(), (self.matter / 'source.cpp').read_text()

    def test_both_are_applied_and_read_back(self):
        self.assertEqual(self.run_installer().returncode, 0)
        self.assertEqual(self.sources(), ('new connectedhomeip\n', 'new esp_matter\n'))
        self.assertEqual((self.matter / 'core.cpp').read_text(), 'new esp_matter\n')
        self.assertEqual(self.run_installer().returncode, 0)

    def test_an_unknown_edit_in_the_second_patch_leaves_the_first_unapplied(self):
        (self.matter / 'core.cpp').write_text('user edit\n')
        self.assertNotEqual(self.run_installer().returncode, 0)
        self.assertEqual(self.sources(), ('old connectedhomeip\n', 'old esp_matter\n'))
        self.assertEqual((self.matter / 'core.cpp').read_text(), 'user edit\n')

    def test_a_checkout_with_only_its_first_patch_is_refused(self):
        (self.matter / 'source.cpp').write_text('new esp_matter\n')
        self.assertNotEqual(self.run_installer().returncode, 0)
        self.assertEqual((self.matter / 'core.cpp').read_text(), 'old esp_matter\n')

    def test_a_checkout_patched_earlier_gains_the_other_patch(self):
        (self.chip / 'source.cpp').write_text('new connectedhomeip\n')
        self.assertEqual(self.run_installer().returncode, 0)
        self.assertEqual(self.sources(), ('new connectedhomeip\n', 'new esp_matter\n'))

    def test_an_unknown_edit_in_one_checkout_leaves_both_untouched(self):
        (self.matter / 'source.cpp').write_text('user edit\n')
        self.assertNotEqual(self.run_installer().returncode, 0)
        self.assertEqual(self.sources(), ('old connectedhomeip\n', 'user edit\n'))

    def test_a_different_commit_of_one_checkout_leaves_both_untouched(self):
        self.git(self.matter, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid',
                 'commit', '--allow-empty', '-qm', 'different SDK')
        self.assertNotEqual(self.run_installer().returncode, 0)
        self.assertEqual(self.sources(), ('old connectedhomeip\n', 'old esp_matter\n'))

    def test_a_checkout_without_a_patch_is_refused(self):
        patches = json.loads((self.repo / 'sdk-patches.json').read_text())
        patches['esp_idf'] = []
        (self.repo / 'sdk-patches.json').write_text(json.dumps(patches))
        self.assertNotEqual(self.run_installer().returncode, 0)
        self.assertEqual(self.sources(), ('old connectedhomeip\n', 'old esp_matter\n'))


class PinnedPatchFilesTest(unittest.TestCase):
    def test_every_patch_touches_exactly_the_files_the_lock_names(self):
        repo = Path(__file__).resolve().parents[1]
        locked = json.loads((repo / 'sdk-patches.json').read_text())
        patches = {'connectedhomeip': ['wifi-broker.patch'],
                   'esp_matter': ['unused-clusters.patch', 'start-result.patch']}
        self.assertEqual(set(locked), set(patches))
        for name, names in patches.items():
            touched = []
            for patch in names:
                text = (repo / 'tools/sdk-patches' / patch).read_text()
                touched += [line[6:].strip() for line in text.splitlines() if line.startswith('+++ b/')]
            self.assertEqual(len(touched), len(set(touched)), name)  # no file in two patches
            self.assertEqual(set(touched), {entry['path'] for entry in locked[name]}, name)

    def test_the_start_result_patch_leaves_start_unchanged(self):
        # Only lines that record the result and read it back: start() returns what it always did.
        repo = Path(__file__).resolve().parents[1]
        text = (repo / 'tools/sdk-patches/start-result.patch').read_text()
        self.assertFalse([line for line in text.splitlines()
                          if line.startswith('-') and not line.startswith('---')])
        self.assertIn('+esp_err_t chip_init_result()', text)

    def test_the_cluster_patch_follows_the_three_options(self):
        repo = Path(__file__).resolve().parents[1]
        added = [line[1:].strip() for line in
                 (repo / 'tools/sdk-patches/unused-clusters.patch').read_text().splitlines()
                 if line.startswith('+') and not line.startswith('+++')]
        for option in ('CONFIG_SUPPORT_LEVEL_CONTROL_CLUSTER', 'CONFIG_SUPPORT_SCENES_CLUSTER',
                       'CONFIG_SUPPORT_COLOR_CONTROL_CLUSTER'):
            self.assertTrue(any(line == '#ifdef ' + option for line in added), option)
            self.assertIn(option + '=n\n', (repo / 'sdkconfig.defaults').read_text())


class CommitMarkerLifetimeTest(unittest.TestCase):
    def test_production_clear_marker_key_survives_both_calls(self):
        repo = Path(__file__).resolve().parents[1]
        patch = (repo / 'tools/sdk-patches/wifi-broker.patch').read_text()
        body = patch[patch.index('+CHIP_ERROR FabricTable::ClearCommitMarker()'):]
        body = body[:body.index('\n }') + 3]
        body = '\n'.join(line[1:] for line in body.splitlines()
                         if line.startswith(('+', ' ')))
        fixture = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
using CHIP_ERROR = int;
constexpr int CHIP_NO_ERROR=0, CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND=1,
              CHIP_ERROR_PERSISTED_STORAGE_FAILED=2;
#define VerifyOrReturnError(condition, error) if (!(condition)) return error
struct Key {
  char name[16]="g/fs/c";
  ~Key() { memset(name, 0, sizeof(name)); }
  const char *KeyName() const { return name; }
};
struct DefaultStorageKeyAllocator { static Key FabricTableCommitMarkerKey() { return {}; } };
struct Storage {
  unsigned calls=0;
  int SyncDeleteKeyValue(const char *key) {
    assert(!strcmp(key,"g/fs/c")); ++calls; return 0;
  }
  int SyncGetKeyValue(const char *key, uint8_t *, uint16_t &) {
    assert(!strcmp(key,"g/fs/c")); ++calls; return 1;
  }
};
struct FabricTable {
  Storage *mStorage;
  static constexpr unsigned CommitMarkerContextTLVMaxSize() { return 32; }
  int ClearCommitMarker();
};
'''
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp)/'marker.cpp'
            source.write_text(fixture + body + '\nint main() { Storage s; FabricTable t{&s}; '
                              'assert(t.ClearCommitMarker()==0); assert(s.calls==2); }\n')
            binary = Path(tmp)/'marker'
            subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++17',
                            '-fsanitize=address,undefined', str(source), '-o', str(binary)],
                           check=True, capture_output=True)
            subprocess.run([str(binary)], check=True, capture_output=True)

if __name__ == '__main__':
    unittest.main()
