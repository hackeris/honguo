#!/usr/bin/env python3
"""Build an immutable iDroid source tree or rebase Honguo's patch series in a disposable clone."""

import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


PORT = Path(__file__).resolve().parent
APP = PORT.parents[1]
DEFAULT_STORE = APP / ".generated/idroid"
PATCH_NAME = re.compile(r"[a-z0-9][a-z0-9._-]*\.patch")
COMMIT = re.compile(r"[0-9a-f]{40}")


def git(repo, *args):
    return subprocess.check_output(
        ["git", "-C", str(repo), "-c", "core.autocrlf=false", "-c", "commit.gpgsign=false",
         "-c", "diff.suppressBlankEmpty=true", *args])


def oid(repo, *args):
    return git(repo, *args).decode().strip()


def inputs(port):
    base = (port / "upstream.lock").read_text().strip()
    if not COMMIT.fullmatch(base):
        raise ValueError("upstream.lock must contain a full commit ID")
    folder = port / "patches"
    names = (folder / "series").read_text().splitlines()
    if any(not PATCH_NAME.fullmatch(name) for name in names) or len(set(names)) != len(names):
        raise ValueError("invalid or duplicate patch in series")
    if {f.name for f in folder.glob("*.patch")} != set(names):
        raise ValueError("patches/series does not match patches/*.patch")
    digest = hashlib.sha256(base.encode())
    patches = []
    for name in names:
        patch = folder / name
        if patch.is_symlink() or not patch.is_file():
            raise ValueError(f"expected a regular file: {patch}")
        digest.update(name.encode() + b"\0" + hashlib.sha256(patch.read_bytes()).digest())
        patches.append(patch)
    return base, patches, digest.hexdigest()


def copy_revision(source, dest, revision):
    # A shallow clone can omit a commit that has only been fetched into
    # origin/main. Always obtain the requested revision from the local source.
    git(dest, "fetch", "--quiet", "--no-tags", "--update-shallow", "--", str(source), revision)


def checkout(source, dest, base):
    git(source, "cat-file", "-e", base + "^{commit}")
    git(source, "clone", "--quiet", "--no-hardlinks", "--no-checkout", "--", str(source), str(dest))
    copy_revision(source, dest, base)
    git(dest, "switch", "--quiet", "--detach", base)


def apply(repo, patches, commit=False):
    for patch in patches:
        git(repo, "apply", "--index", "--whitespace=error", str(patch))
        if commit:
            git(repo, "commit", "-q", "-m", patch.name)


def verify(repo, base):
    stamp = (repo / ".git/honguo-tree").read_text().strip()
    if (oid(repo, "rev-parse", "HEAD") != base or oid(repo, "write-tree") != stamp or
            git(repo, "diff", "--name-only") or git(repo, "ls-files", "-o", "--exclude-standard")):
        raise ValueError(f"modified iDroid staging tree {repo}, move it aside and prepare again")


def prepare(port, source, store):
    base, patches, digest = inputs(port)
    repo = store / digest
    store.mkdir(parents=True, exist_ok=True)
    if not repo.exists():
        with tempfile.TemporaryDirectory(dir=store, prefix="prepare-") as tmp:
            stage = Path(tmp) / "src"
            checkout(source, stage, base)
            apply(stage, patches)
            if inputs(port)[2] != digest:
                raise ValueError("patches changed while preparing iDroid")
            (stage / ".git/honguo-tree").write_text(oid(stage, "write-tree") + "\n")
            try:
                stage.rename(repo)
            except OSError:
                if not repo.is_dir():
                    raise
    verify(repo, base)
    with tempfile.NamedTemporaryFile(mode="w", dir=store, delete=False) as marker:
        marker.write(digest + "\n")
    os.replace(marker.name, store / "active")
    return repo


def resolve(port, store):
    base, _, digest = inputs(port)
    if (store / "active").read_text().strip() != digest:
        raise ValueError("iDroid pin or patches changed, run upstream.py prepare again")
    verify(store / digest, base)
    return store / digest


def rebase(port, source, candidate, dest):
    base, patches, _ = inputs(port)
    if not COMMIT.fullmatch(candidate):
        raise ValueError("specify the full candidate commit ID")
    if dest.exists():
        raise ValueError(f"review clone already exists: {dest}")
    git(source, "merge-base", "--is-ancestor", base, candidate)
    checkout(source, dest, base)
    if candidate != base:
        copy_revision(source, dest, candidate)
    # These synthetic commits exist only in the review clone.
    git(dest, "config", "--local", "user.name", "Honguo patch review")
    git(dest, "config", "--local", "user.email", "patch-review@localhost")
    apply(dest, patches, commit=True)
    for ref, value in [("base", base), ("before", "HEAD"), ("candidate", candidate)]:
        git(dest, "update-ref", "refs/honguo/" + ref, value)
    git(dest, "switch", "-q", "-c", "honguo-review")
    git(dest, "rebase", "--onto", candidate, base)


def export(repo, dest):
    base = oid(repo, "rev-parse", "refs/honguo/candidate")
    if dest.exists() or git(repo, "status", "--porcelain"):
        raise ValueError("export requires a clean review clone and a new output directory")
    if oid(repo, "branch", "--show-current") != "honguo-review":
        raise ValueError("finish the rebase before export")
    git(repo, "merge-base", "--is-ancestor", base, "HEAD")
    commits = oid(repo, "rev-list", "--reverse", "--parents", base + "..HEAD").splitlines()
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        proposal = Path(tmp) / "port"
        patches = proposal / "patches"
        patches.mkdir(parents=True)
        (proposal / "upstream.lock").write_text(base + "\n")
        names = []
        for line in commits:
            commit, parent = line.split()
            name = oid(repo, "log", "-1", "--format=%s", commit)
            if not PATCH_NAME.fullmatch(name) or name in names:
                raise ValueError(f"commit subject must be a unique patch filename: {name}")
            names.append(name)
            (patches / name).write_bytes(git(repo, "diff", "--no-ext-diff", "--full-index",
                                             "--binary", parent, commit))
        (patches / "series").write_text("".join(name + "\n" for name in names))
        staged = prepare(proposal, repo, Path(tmp) / "verify")
        if oid(staged, "write-tree") != oid(repo, "rev-parse", "HEAD^{tree}"):
            raise ValueError("exported patches do not reproduce the reviewed tree")
        proposal.rename(dest)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=Path, default=PORT, help="directory with upstream.lock and patches/")
    parser.add_argument("--source", type=Path, default=APP.parent / ".temp/iDroid")
    parser.add_argument("--store", type=Path, default=DEFAULT_STORE)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("prepare")
    commands.add_parser("resolve")
    upgrade = commands.add_parser("rebase")
    upgrade.add_argument("candidate")
    upgrade.add_argument("dest", type=Path)
    write = commands.add_parser("export")
    write.add_argument("repo", type=Path)
    write.add_argument("dest", type=Path)
    args = parser.parse_args()
    if args.command == "prepare":
        print(prepare(args.port.resolve(), args.source.resolve(), args.store.resolve()))
    elif args.command == "resolve":
        print(resolve(args.port.resolve(), args.store.resolve()))
    elif args.command == "rebase":
        rebase(args.port.resolve(), args.source.resolve(), args.candidate, args.dest.resolve())
    else:
        export(args.repo.resolve(), args.dest.resolve())


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"iDroid: {error}")
