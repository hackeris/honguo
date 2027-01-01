"""Exercise the update workflow using only local, disposable Git repositories."""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


TOOL = Path(__file__).resolve().parents[1] / "upstream.py"


def git(repo, *args):
    return subprocess.check_output(["git", "-C", repo, "-c", "commit.gpgsign=false", *args]).decode().strip()


class UpdateTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.source = self.root / "upstream"
        self.source.mkdir()
        git(self.source, "init", "-q", "-b", "main")
        git(self.source, "config", "user.name", "Test")
        git(self.source, "config", "user.email", "test@localhost")
        self.base = self.commit("hello", "upstream\n")
        self.port = self.root / "port"
        self.patches = self.port / "patches"
        self.patches.mkdir(parents=True)
        (self.port / "upstream.lock").write_text(self.base + "\n")
        (self.patches / "series").write_text("change.patch\n")
        (self.source / "hello").write_text("local\n")
        diff = git(self.source, "diff", "--full-index")
        (self.patches / "change.patch").write_text(diff + "\n")
        (self.source / "hello").write_text("upstream\n")
        self.review = self.root / "review"
        self.proposal = self.root / "proposal"

    def commit(self, name, content):
        (self.source / name).write_text(content)
        git(self.source, "add", name)
        git(self.source, "commit", "-q", "-m", name)
        return git(self.source, "rev-parse", "HEAD")

    def tool(self, *args, success=True):
        result = subprocess.run([sys.executable, TOOL, "--port", self.port, "--store", self.root / "store",
                                 "--source", self.source, *args], capture_output=True, text=True)
        self.assertEqual(result.returncode == 0, success, result.stderr)
        return result.stdout.strip()

    def test_replay_ignores_upstream_workspace_and_detects_edits(self):
        (self.source / "hello").write_text("uncommitted\n")
        repo = Path(self.tool("prepare"))
        self.assertEqual((repo / "hello").read_text(), "local\n")
        self.assertEqual((self.source / "hello").read_text(), "uncommitted\n")
        self.assertEqual(self.tool("prepare"), str(repo))
        (repo / "hello").write_text("unexpected\n")
        self.tool("resolve", success=False)
        git(repo, "add", "hello")
        self.tool("prepare", success=False)

    def test_rejects_stale_or_invalid_series(self):
        self.tool("prepare")
        series = self.patches / "series"
        for names in ["", "change.patch\nchange.patch\n", "../change.patch\n", "absent.patch\n"]:
            series.write_text(names)
            self.tool("prepare", success=False)
        series.write_text("change.patch\n")
        (self.patches / "change.patch").write_text("not a patch\n")
        self.tool("resolve", success=False)
        self.tool("prepare", success=False)

    def test_rebase_and_export_do_not_replace_active_build(self):
        old = self.tool("prepare")
        candidate = self.commit("independent", "new\n")
        self.tool("rebase", candidate, self.review)
        self.tool("export", self.review, self.proposal)
        self.assertEqual((self.proposal / "upstream.lock").read_text().strip(), candidate)
        self.assertEqual((self.proposal / "patches/series").read_text(), "change.patch\n")
        self.assertEqual((self.review / "hello").read_text(), "local\n")
        self.assertEqual(self.tool("resolve"), old)
        self.assertEqual(git(self.source, "status", "--porcelain"), "")
        self.tool("export", self.review, self.proposal, success=False)

    def test_prepare_and_rebase_use_a_fetched_shallow_revision(self):
        origin = self.source
        self.source = self.root / "shallow"
        git(self.root, "clone", "--depth=1", origin.as_uri(), self.source)
        (origin / "independent").write_text("new\n")
        git(origin, "add", "independent")
        git(origin, "commit", "-qm", "advance origin")
        candidate = git(origin, "rev-parse", "HEAD")
        git(self.source, "fetch", "--depth=2", "origin", "main")
        self.assertEqual(git(self.source, "rev-parse", "HEAD"), self.base)
        self.tool("rebase", candidate, self.review)
        self.assertEqual((self.review / "independent").read_text(), "new\n")
        (self.port / "upstream.lock").write_text(candidate + "\n")
        prepared = Path(self.tool("prepare"))
        self.assertEqual((prepared / "independent").read_text(), "new\n")

    def test_upstreamed_change_drops_out(self):
        candidate = self.commit("hello", "local\n")
        self.tool("rebase", candidate, self.review)
        self.tool("export", self.review, self.proposal)
        self.assertEqual((self.proposal / "patches/series").read_text(), "")

    def test_conflict_can_be_resolved_before_export(self):
        candidate = self.commit("hello", "other\n")
        self.tool("rebase", candidate, self.review, success=False)
        self.assertIn("UU hello", git(self.review, "status", "--porcelain"))
        self.tool("export", self.review, self.proposal, success=False)
        self.assertFalse(self.proposal.exists())
        (self.review / "hello").write_text("merged\n")
        git(self.review, "add", "hello")
        git(self.review, "-c", "core.editor=true", "rebase", "--continue")
        self.tool("export", self.review, self.proposal)
        self.assertIn("+merged", (self.proposal / "patches/change.patch").read_text())
        self.assertEqual((self.port / "upstream.lock").read_text().strip(), self.base)


if __name__ == "__main__":
    unittest.main()
