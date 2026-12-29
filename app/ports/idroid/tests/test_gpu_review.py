# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise both GPU patch queues against disposable, offline upstream repositories."""

import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "gpu"))
import review
from upstream import checkout, git, oid


def commit(repo, file, content):
    (repo / file).write_text(content + "\n")
    git(repo, "add", file)
    git(repo, "commit", "-qm", "input")
    return oid(repo, "rev-parse", "HEAD^{tree}")


class GPUReview(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.old = self.root / "old"
        self.new = self.root / "new"
        self.dest = self.root / "review"
        self.out = self.root / "candidate"
        trees, patches = {}, {}
        for name in review.build.REPOS:
            old = self.old / name
            new = self.new / name
            old.mkdir(parents=True)
            git(old, "init", "-q", "-b", "main")
            git(old, "config", "user.name", "Test")
            git(old, "config", "user.email", "test@localhost")
            before = commit(old, "common", name)
            checkout(old, new, "HEAD")
            git(new, "config", "user.name", "Test")
            git(new, "config", "user.email", "test@localhost")
            commit(new, "upstream", "updated")
            git(old, "switch", "-qc", "port")
            after = commit(old, "common", "adapted")
            delta = self.root / (name + ".patch")
            delta.write_bytes(git(old, "diff", "--full-index", "main", "HEAD"))
            git(old, "switch", "-q", "main")
            trees[name] = {"idroid": before, "honguo": after}
            patches[name] = [delta]
        mock = patch.object(review.build, "inputs", return_value=(trees, patches, ""))
        mock.start()
        self.addCleanup(mock.stop)

    def test_update(self):
        review.begin(self.old, self.new, self.dest)
        review.propose(self.dest, self.out)
        result = json.loads((self.out / "trees.json").read_text())
        for name in review.build.REPOS:
            work = self.dest / name
            self.assertEqual((work / "common").read_text(), "adapted\n")
            self.assertEqual((work / "upstream").read_text(), "updated\n")
            self.assertEqual(result[name]["idroid"], oid(self.new / name, "rev-parse", "HEAD^{tree}"))
            self.assertEqual(result[name]["honguo"], oid(work, "rev-parse", "HEAD^{tree}"))
            self.assertEqual((self.out / "patches" / name / "series").read_text(), name + ".patch\n")

    def test_conflict_does_not_replace_an_input_or_export_partial_series(self):
        first, second = review.build.REPOS
        commit(self.new / first, "common", "incompatible")
        with self.assertRaisesRegex(ValueError, "resolve conflicts"):
            review.begin(self.old, self.new, self.dest)
        self.assertEqual((self.new / first / "common").read_text(), "incompatible\n")
        self.assertEqual((self.old / first / "common").read_text(), first + "\n")
        self.assertEqual((self.dest / second / "common").read_text(), "adapted\n")
        with self.assertRaises(ValueError):
            review.propose(self.dest, self.out)
        self.assertFalse(self.out.exists())


if __name__ == "__main__":
    unittest.main()
