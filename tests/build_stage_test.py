"""Exercise the actual build script's rsync command on synthetic source mirrors."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import time
import unittest


class BuildStageTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="3h-stage-fixture-")
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.source, self.stage = root / "source", root / "stage"
        (self.source / "main").mkdir(parents=True)
        self.stage.mkdir()
        self.source_file = self.source / "main" / "fixture.cpp"
        self.stage_file = self.stage / "main" / "fixture.cpp"
        self.source_file.write_text("const int revision = 1;\n")
        self.old_time = time.time_ns() - 60_000_000_000
        os.utime(self.source_file, ns=(self.old_time, self.old_time))
        script = (Path(__file__).resolve().parents[1] / "tools/build-firmware.sh").read_text()
        commands = script.replace("\\\n", " ").splitlines()
        command = next(line for line in commands if line.startswith("rsync "))
        replacements = {"$repo/": str(self.source) + "/", "$stage/": str(self.stage) + "/"}
        self.command = [replacements.get(arg, arg) for arg in shlex.split(command)]
        self.assertEqual(self.command[-2:], list(replacements.values()))

    def sync(self):
        subprocess.run(self.command, check=True, capture_output=True)

    def test_backdated_same_size_edit_invalidates_old_object(self):
        self.sync()
        # Represents compilation from the previous mirror, after a backdated edit.
        object_time = time.time_ns()
        self.source_file.write_text("const int revision = 2;\n")
        os.utime(self.source_file, ns=(self.old_time, self.old_time))
        self.sync()
        self.assertEqual(self.stage_file.read_bytes(), self.source_file.read_bytes())
        self.assertGreaterEqual(self.stage_file.stat().st_mtime_ns, object_time)

    def test_unchanged_content_keeps_mirror_timestamp(self):
        self.sync()
        before = self.stage_file.stat().st_mtime_ns
        os.utime(self.source_file, None)  # Metadata-only change, not a source change.
        self.sync()
        self.assertEqual(self.stage_file.stat().st_mtime_ns, before)

    def test_build_and_private_exclusions_are_preserved(self):
        (self.source / "synthetic.pem").write_text("not a key; exclusion fixture\n")
        (self.source / "sdkconfig").write_text("synthetic local override\n")
        (self.stage / ".3h-build-stage").touch()
        (self.stage / "build").mkdir()
        (self.stage / "build" / "fixture.obj").write_text("synthetic object\n")
        self.sync()
        self.assertFalse((self.stage / "synthetic.pem").exists())
        self.assertFalse((self.stage / "sdkconfig").exists())
        self.assertTrue((self.stage / ".3h-build-stage").exists())
        self.assertTrue((self.stage / "build" / "fixture.obj").exists())


if __name__ == "__main__":
    unittest.main()
