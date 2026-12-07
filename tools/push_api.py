#!/usr/bin/env python3
"""Push a commit with the REST API instead of git.

`git push` talks to github.com:443, which some egress proxies refuse
(`CONNECT tunnel failed, response 502`) even though api.github.com is fine.
This script builds the same commit through the REST API: blobs -> tree ->
commit -> ref update, so the remote tree ends up byte-identical to the local
one, binary files and submodule pointers included.

Blob content is taken from `git cat-file`, never from the working tree, so
line-ending normalisation cannot drift the two trees apart.

The token comes from the credential manager entry git already uses
(`git credential fill`), so nothing secret is stored in the repo.

Usage:
    python tools/push_api.py --owner u --repo r --sync [--message ...]
    python tools/push_api.py --owner u --repo r --verify
    python tools/push_api.py --owner u --repo r --dump-tree
"""
import argparse
import base64
import json
import os
import subprocess
import sys
import urllib.error
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
API = 'https://api.github.com'


def token():
    out = subprocess.check_output(
        ['git', 'credential', 'fill'], cwd=ROOT, text=True,
        input='protocol=https\nhost=github.com\n\n')
    for line in out.splitlines():
        if line.startswith('password='):
            return line.split('=', 1)[1]
    raise SystemExit('no stored credential for github.com (run git push once)')


class Api:
    def __init__(self, tok):
        self.tok = tok

    def call(self, method, path, payload=None):
        data = json.dumps(payload).encode() if payload is not None else None
        req = urllib.request.Request(API + path, data=data, method=method)
        req.add_header('Authorization', 'Bearer ' + self.tok)
        req.add_header('Accept', 'application/vnd.github+json')
        req.add_header('X-GitHub-Api-Version', '2022-11-28')
        if data:
            req.add_header('Content-Type', 'application/json')
        try:
            with urllib.request.urlopen(req, timeout=180) as resp:
                body = resp.read()
        except urllib.error.HTTPError as e:
            raise SystemExit('%s %s -> %d: %s' % (
                method, path, e.code,
                e.read().decode('utf-8', 'replace')[:400]))
        return json.loads(body) if body else {}


def git(*args, binary=False):
    out = subprocess.check_output(('git',) + args, cwd=ROOT)
    return out if binary else out.decode('utf-8').strip()


def local_entries():
    """Every path in HEAD with its git mode, type and object id."""
    out = git('ls-tree', '-r', '-z', 'HEAD')
    entries = {}
    for rec in out.split('\0'):
        if not rec:
            continue
        meta, path = rec.split('\t', 1)
        mode, typ, sha = meta.split()
        entries[path] = (mode, typ, sha)
    return entries


def remote_tree(api, repo, branch):
    ref = api.call('GET', '%s/git/ref/heads/%s' % (repo, branch))
    sha = ref['object']['sha']
    tree = api.call('GET', '%s/git/trees/%s?recursive=1' % (repo, sha))
    entries = {}
    for e in tree.get('tree', []):
        if e['type'] == 'tree':
            continue
        entries[e['path']] = (e['mode'], e['type'], e['sha'])
    return sha, entries


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--owner', required=True)
    ap.add_argument('--repo', required=True)
    ap.add_argument('--branch', default='main')
    ap.add_argument('--message', default=None)
    ap.add_argument('--sync', action='store_true',
                    help='make the remote tree identical to HEAD')
    ap.add_argument('--verify', action='store_true')
    ap.add_argument('--dump-tree', action='store_true')
    args = ap.parse_args()

    api = Api(token())
    repo = '/repos/%s/%s' % (args.owner, args.repo)

    if args.dump_tree:
        head, entries = remote_tree(api, repo, args.branch)
        out = os.path.join(ROOT, 'build', 'remote_tree.json')
        with open(out, 'w', encoding='utf-8') as fh:
            json.dump({p: list(v) for p, v in entries.items()}, fh)
        print('wrote %s (%d entries)' % (out, len(entries)))
        return 0

    if args.verify:
        head, remote = remote_tree(api, repo, args.branch)
        local = local_entries()
        only_remote = sorted(set(remote) - set(local))
        only_local = sorted(set(local) - set(remote))
        diff = sorted(p for p in set(remote) & set(local)
                      if remote[p][2] != local[p][2])
        print('remote %s: %d entries, local %d entries' %
              (head[:10], len(remote), len(local)))
        print('only remote %d %s' % (len(only_remote), only_remote[:5]))
        print('only local  %d %s' % (len(only_local), only_local[:5]))
        print('different   %d %s' % (len(diff), diff[:5]))
        print('MATCH' if not (only_remote or only_local or diff)
              else 'DIFFERENT')
        return 0

    if not args.sync:
        raise SystemExit('nothing to do: pass --sync, --verify or --dump-tree')

    head, remote = remote_tree(api, repo, args.branch)
    local = local_entries()
    print('base %s, remote %d files, local %d files' %
          (head[:10], len(remote), len(local)))

    tree_entries = []
    uploads = 0
    for path, (mode, typ, sha) in sorted(local.items()):
        if typ == 'commit':                     # submodule pointer
            tree_entries.append({'path': path, 'mode': mode,
                                 'type': 'commit', 'sha': sha})
            continue
        if remote.get(path, (None, None, None))[2] == sha:
            continue                            # already there
        raw = git('cat-file', 'blob', sha, binary=True)
        blob = api.call('POST', '%s/git/blobs' % repo, {
            'content': base64.b64encode(raw).decode(),
            'encoding': 'base64'})
        tree_entries.append({'path': path, 'mode': mode,
                             'type': 'blob', 'sha': blob['sha']})
        uploads += 1
        if uploads % 20 == 0:
            print('  uploaded %d' % uploads)

    for path in sorted(set(remote) - set(local)):
        tree_entries.append({'path': path, 'mode': '100644',
                             'type': 'blob', 'sha': None})   # delete
        print('  delete', path)

    print('uploaded %d blobs, %d tree changes' % (uploads, len(tree_entries)))
    if not tree_entries:
        print('remote already matches HEAD')
        return 0

    base = api.call('GET', '%s/git/commits/%s' % (repo, head))
    tree = api.call('POST', '%s/git/trees' % repo, {
        'base_tree': base['tree']['sha'], 'tree': tree_entries})

    message = args.message or git('log', '-1', '--pretty=%B')
    author = {'name': git('config', 'user.name'),
              'email': git('config', 'user.email'),
              'date': git('log', '-1', '--pretty=%aI')}
    commit = api.call('POST', '%s/git/commits' % repo, {
        'message': message, 'tree': tree['sha'], 'parents': [head],
        'author': author, 'committer': author})
    api.call('PATCH', '%s/git/refs/heads/%s' % (repo, args.branch),
             {'sha': commit['sha'], 'force': False})
    print('pushed %s -> %s/%s' % (commit['sha'][:10], args.owner, args.branch))
    return 0


if __name__ == '__main__':
    sys.exit(main())
