"""Check the Pharo 15 names in the Seeker test image."""

from pathlib import Path
import runpy
import tempfile
import unittest


update_classes = runpy.run_path(
    str(Path(__file__).with_name("patches") / "maxwills-seekerdebugger.py")
)["update_classes"]


class SeekerLoadTest(unittest.TestCase):
    def test_extension_and_class_references(self):
        with tempfile.TemporaryDirectory() as temp:
            package = Path(temp)
            (package / "RBProgramNode.extension.st").write_text("Extension { #name : #RBProgramNode }")
            (package / "StInspector.extension.st").write_text("StInspector class >> on: anObject []")
            other = package / "SeekerInspector.class.st"
            other.write_text("#StInspector. RBProgramNode. StInspectorModel. aStInspector")
            update_classes(package)
            update_classes(package)
            self.assertEqual((package / "OCProgramNode.extension.st").read_text(),
                             "Extension { #name : #OCProgramNode }")
            self.assertEqual((package / "StInspectorPresenter.extension.st").read_text(),
                             "StInspectorPresenter class >> on: anObject []")
            self.assertEqual(other.read_text(),
                             "#StInspectorPresenter. OCProgramNode. StInspectorModel. aStInspector")
            self.assertFalse((package / "StInspector.extension.st").exists())
            self.assertFalse((package / "RBProgramNode.extension.st").exists())
