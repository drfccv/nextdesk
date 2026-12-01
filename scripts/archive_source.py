#!/usr/bin/env python3
"""Create a source archive from a commit and its pinned MiniRTC gitlink."""

import argparse
import gzip
from pathlib import Path
import subprocess
import tarfile
import tempfile


ROOT = Path(__file__).resolve().parents[1]
MINIRTC = Path('deps/submodules/minirtc')


def git(root, *args):
    return subprocess.check_output(['git', '-C', str(root), *args], text=True).strip()


def append_git_tree(output, repository, revision, prefix):
    command = ['git', '-C', str(repository), 'archive', '--format=tar',
               f'--prefix={prefix}/', revision]
    with tempfile.TemporaryFile() as archive:
        subprocess.run(command, stdout=archive, check=True)
        archive.seek(0)
        with tarfile.open(fileobj=archive, mode='r:') as tree:
            for member in tree:
                output.addfile(member, tree.extractfile(member) if member.isfile() else None)


def make_archive(ref, output):
    revision = git(ROOT, 'rev-parse', '--verify', f'{ref}^{{commit}}')
    gitlink = git(ROOT, 'ls-tree', revision, '--', MINIRTC.as_posix())
    header, _, path = gitlink.partition('\t')
    fields = header.split()
    if path != MINIRTC.as_posix() or len(fields) != 3 or fields[:2] != ['160000', 'commit']:
        raise ValueError(f'{revision} does not pin {MINIRTC}')
    mini_repo = ROOT / MINIRTC
    mini_revision = git(mini_repo, 'rev-parse', '--verify', f'{fields[2]}^{{commit}}')
    if Path(git(mini_repo, 'rev-parse', '--show-toplevel')).resolve() != mini_repo:
        raise ValueError(f'Initialize the {MINIRTC} submodule before creating the archive')
    prefix = f'nextdesk-{revision[:12]}'
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=output.parent, delete=False) as temporary:
        temp_path = Path(temporary.name)
        try:
            with gzip.GzipFile(fileobj=temporary, mode='wb', filename='', mtime=0) as compressed:
                with tarfile.open(fileobj=compressed, mode='w|') as bundle:
                    append_git_tree(bundle, ROOT, revision, prefix)
                    append_git_tree(bundle, mini_repo, mini_revision, f'{prefix}/{MINIRTC.as_posix()}')
            temporary.close()
            temp_path.replace(output)
        finally:
            temporary.close()
            temp_path.unlink(missing_ok=True)
    print(f'{output} (NextDesk {revision}, MiniRTC {mini_revision})')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--ref', default='HEAD')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    make_archive(args.ref, args.output)
