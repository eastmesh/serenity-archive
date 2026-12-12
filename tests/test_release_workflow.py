from pathlib import Path
import unittest


class ReleaseWorkflowTests(unittest.TestCase):
    def test_release_workflow_runs_checks_and_per_board_builds_for_v050_tag(self):
        workflow = Path(".github/workflows/build.yml").read_text()

        self.assertIn("on:", workflow)
        self.assertIn("branches: [main]", workflow)
        self.assertIn("'v*'", workflow)
        self.assertIn("softprops/action-gh-release@v2", workflow)
        self.assertIn("actions/download-artifact@v4", workflow)
        self.assertIn("needs: [check, build]", workflow)
        self.assertIn("contents: write", workflow)
        self.assertIn("SHA256SUMS", workflow)
        self.assertIn("{path.name}", workflow)

    def test_release_workflow_publishes_only_after_every_per_board_image_exists(self):
        workflow = Path(".github/workflows/build.yml").read_text()
        publish = workflow.split("publish-release:", 1)[-1]

        self.assertIn("needs: [check, build]", publish)
        self.assertIn("refs/tags/v", publish)
        self.assertIn("expected_ota", publish)
        self.assertIn("len(merged)", publish)
        self.assertIn("release-assets/*.bin", publish)
        self.assertIn("firmware-merged.bin", workflow)
        self.assertIn('expected_ota = {f"serenity-{env}.bin" for env in expected}', publish)
        self.assertIn('expected_merged = {f"serenity-{env}-merged.bin" for env in expected}', publish)
        self.assertIn("Version tags such as `v0.5.0` also build every target and publish a GitHub release", Path("README.md").read_text())

    def test_release_assets_and_title_carry_the_serenity_name(self):
        workflow = Path(".github/workflows/build.yml").read_text()

        self.assertIn('"out/serenity-${{ matrix.env }}.bin"', workflow)
        self.assertIn('"out/serenity-${{ matrix.env }}-merged.bin"', workflow)
        self.assertIn("name: serenity-${{ matrix.env }}", workflow)
        self.assertIn("name: Serenity Firmware ${{ github.ref_name }}", workflow)
        self.assertNotIn("Farscape", workflow)
