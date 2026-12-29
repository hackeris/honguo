#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Rebase Honguo GPU changes over the trees produced by iDroid's gpu-sources.sh."""

import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

import build
from upstream import apply, checkout, export, git, oid


def begin(current, candidate, review):
    trees, patches, _ = build.inputs()
    if review.exists():
        raise ValueError(f"review already exists: {review}")
    for name in build.REPOS:
        if oid(current / name, "rev-parse", "HEAD^{tree}") != trees[name]["idroid"]:
            raise ValueError(f"wrong base tree for {name}")
        git(candidate / name, "rev-parse", "--verify", "HEAD^{commit}")
    review.mkdir(parents=True)
    # iDroid reconstructs its patch stacks as local commits. Their trees are
    # stable, but commit dates and parentage need not be the same across runs.
    for name in build.REPOS:
        repo = review / name
        base = oid(current / name, "rev-parse", "HEAD")
        checkout(current / name, repo, base)
        git(repo, "config", "--local", "user.name", "Honguo GPU review")
        git(repo, "config", "--local", "user.email", "gpu-review@localhost")
        apply(repo, patches[name], commit=True)
        if oid(repo, "rev-parse", "HEAD^{tree}") != trees[name]["honguo"]:
            raise ValueError(f"{name} patches no longer match trees.json")
        git(repo, "fetch", "-q", "--no-tags", "--no-write-fetch-head",
            str(candidate / name), "HEAD:refs/honguo/candidate")
        git(repo, "update-ref", "refs/honguo/base", base)
        git(repo, "update-ref", "refs/honguo/before", "HEAD")
        git(repo, "switch", "-q", "-c", "honguo-review")
    conflicts = []
    for name in build.REPOS:
        try:
            git(review / name, "rebase", "--onto", "refs/honguo/candidate", "refs/honguo/base")
        except subprocess.CalledProcessError:
            conflicts.append(str(review / name))
    if conflicts:
        raise ValueError("resolve conflicts and continue the rebase in " + ", ".join(conflicts))


def propose(review, destination):
    if destination.exists():
        raise ValueError(f"proposal already exists: {destination}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as temporary:
        root = Path(temporary)
        proposal = root / "proposal"
        (proposal / "patches").mkdir(parents=True)
        trees = {}
        for name in build.REPOS:
            repo = review / name
            generated = root / name
            export(repo, generated)
            patches = generated / "patches"
            for patch in patches.glob("*.patch"):
                text = patch.read_text()
                if "GIT binary patch" in text or "Binary files " in text:
                    raise ValueError(f"binary GPU patch: {patch.name}")
            patches.rename(proposal / "patches" / name)
            trees[name] = {
                "idroid": oid(repo, "rev-parse", "refs/honguo/candidate^{tree}"),
                "honguo": oid(repo, "rev-parse", "HEAD^{tree}"),
            }
        (proposal / "trees.json").write_text(json.dumps(trees, indent=2) + "\n")
        proposal.rename(destination)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(required=True)
    start = actions.add_parser("rebase")
    for arg in ["current", "candidate", "review"]:
        start.add_argument(arg, type=Path)
    start.set_defaults(run=lambda args: begin(args.current.resolve(), args.candidate.resolve(), args.review.resolve()))
    save = actions.add_parser("export")
    for arg in ["review", "proposal"]:
        save.add_argument(arg, type=Path)
    save.set_defaults(run=lambda args: propose(args.review.resolve(), args.proposal.resolve()))
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    try:
        main()
    except (OSError, KeyError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"gpu review: {error}")
