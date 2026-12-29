#!/usr/bin/env python3
"""Checks that no layer of the kernel refers to a layer above it (docs/design/02-structure.md 2.1).

  layer_check.py [--stale] ALLOW OBJDIR NM [OBJ...]
      Matches the undefined symbols of the objects under OBJDIR (only of OBJ... when given)
      with the objects that define them. A reference from a lower layer to an upper one that
      ALLOW does not list is printed and the exit status is 1. A line of ALLOW whose source
      file is gone is told. --stale also prints the lines that this build has no reference
      for; another target or configuration may still need them.
  layer_check.py --write ALLOW OBJDIR NM [OBJDIR NM...]
      Rewrites ALLOW with the references of all the builds given. Lines stay in their group,
      under its comment; new ones go to a group "NO REASON" at the end, and the check still
      fails for them until they are moved to a group with a reason. Give a build of every target, with
      and without KTEST=1: what none of them refers to is taken out.

ALLOW has a line "caller.o callee.o" for each pair of files, in groups with the reason above
them as a comment. It is one list for all the targets and configurations.
"""
import collections
import os
import subprocess
import sys

# prefix, rank as the caller, rank as the callee; the first match is taken. A reference is
# wrong when the caller's rank is lower than the callee's.
# - The start (inittask, sysinit, usermain) calls every layer in turn and is called by none.
# - Drivers and the machine-dependent part run on the tasks, the synchronization and the memory
#   functions of the core, so every layer may call the core.
# - The composition of windows (libcompose) is used by the drivers of the GPUs too, so it calls
#   nothing above them.
# - The libraries for the screen (libtv, librtad, libshc) belong with the outer kernel. The
#   other ones may be used by every layer, but do not call an application.
LAYERS = (
    ('tests/', 6, 6),
    ('kernel/inittask/', 5, 5), ('kernel/sysinit/', 5, 5), ('kernel/usermain/', 5, 5),
    ('kernel/tkernel/', 1, 0), ('kernel/tstdlib/', 1, 0),
    ('kernel/sysdepend/', 0, 0), ('device/', 0, 0), ('lib/libtm/', 0, 0),
    ('peripheral_kernel/', 2, 2),
    ('outer_kernel/', 3, 3),
    ('lib/libtv/', 3, 3), ('lib/librtad/', 3, 3), ('lib/libshc/', 3, 3),
    ('lib/libcompose/', 0, 0),
    ('lib/', 3, 0),
    ('application/', 4, 4),
)
TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NEW_GROUP = '# NO REASON: not allowed until moved to a group with a reason, or the reference is removed'


def ranks(obj):
    for prefix, caller, callee in LAYERS:
        if obj.startswith(prefix):
            return caller, callee
    sys.exit(f'layer_check: {obj}: no layer is known for this directory (LAYERS)')


def upward_refs(objdir, nm, objs):
    """{(caller, callee): symbols} of one build, and the objects it has."""
    if objs:
        objs = [os.path.relpath(o, objdir) for o in objs]
    else:
        objs = [os.path.relpath(os.path.join(d, f), objdir)
                for d, _, files in os.walk(objdir) for f in files if f.endswith('.o')]
    if not objs:
        sys.exit(f'layer_check: {objdir}: no objects')
    out = subprocess.run([nm, '-A', '-g', *objs], cwd=objdir, check=True,
                         stdout=subprocess.PIPE, text=True).stdout
    defined, undefined = {}, []
    for line in out.splitlines():
        obj, rest = line.split(':', 1)
        kind, sym = rest.split()[-2:]
        if kind in 'Uwv':
            undefined.append((obj, sym))
        elif kind not in 'WV' or sym not in defined:    # the linker prefers a strong definition
            defined[sym] = obj
    rank = {o: ranks(o) for o in objs}
    refs = collections.defaultdict(set)
    for obj, sym in undefined:
        target = defined.get(sym)       # None: libgcc, or an object made outside this tree
        if target and rank[obj][0] < rank[target][1]:
            refs[obj, target].add(sym)
    return refs, set(objs)


def read_allow(path):
    """The groups of the list, separated by empty lines: (comment lines, pairs)."""
    groups = [([], [])]
    with open(path, encoding='utf-8') as f:
        for no, line in enumerate(f, 1):
            line = line.strip()
            if not line:
                groups.append(([], []))
            elif line.startswith('#'):
                groups[-1][0].append(line)
            elif len(line.split()) == 2:
                groups[-1][1].append(tuple(line.split()))
            else:
                sys.exit(f'{path}:{no}: not "caller.o callee.o"')
    return [g for g in groups if g != ([], [])]


def with_reason(groups):
    """The groups that count: a pair without a reason is not allowed."""
    return [(c, p) for c, p in groups if not p or (c and c[0] != NEW_GROUP)]


def pairs_of(groups):
    return {x for _, pairs in groups for x in pairs}


def write_allow(path, refs):
    old = with_reason(read_allow(path)) if os.path.exists(path) else []
    listed = pairs_of(old)
    new = sorted(set(refs) - listed)
    groups = []
    for comments, pairs in old:
        kept = [x for x in pairs if x in refs]
        if kept or not pairs:
            groups.append((comments, kept))
        else:
            print('group taken out, nothing refers so any more:', *comments, sep='\n  ')
    if new:
        groups.append(([NEW_GROUP], new))
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n\n'.join('\n'.join(c + [' '.join(x) for x in p]) for c, p in groups) + '\n')
    for a, b in new:
        print(f'no reason yet: {a} -> {b}: {" ".join(sorted(refs[a, b]))}')
    print(f'{path}: {len(refs)} pairs, {len(new)} without a reason, '
          f'{len(listed - set(refs))} taken out')


def has_source(obj):
    return any(os.path.exists(os.path.join(TOP, obj[:-2] + ext)) for ext in ('.c', '.S'))


def main():
    args = sys.argv[1:]
    opts = {a for a in args if a.startswith('--')}
    args = [a for a in args if not a.startswith('--')]
    write = '--write' in opts
    if opts - {'--write', '--stale'} or len(args) < 3 or (write and len(args) % 2 == 0):
        sys.exit(__doc__)
    allow = args[0]
    if write:
        refs = {}
        for objdir, nm in zip(args[1::2], args[2::2]):
            refs.update(upward_refs(objdir, nm, [])[0])
        write_allow(allow, refs)
        return 0

    refs, objs = upward_refs(args[1], args[2], args[3:])
    listed = pairs_of(with_reason(read_allow(allow)))
    for a, b in sorted(listed - set(refs)):
        if not all(o in objs or has_source(o) for o in (a, b)):
            print(f'layer_check: {a} -> {b}: a file is gone; the line may be taken out')
        elif '--stale' in opts:
            why = 'no reference' if {a, b} <= objs else 'not in this build'
            print(f'layer_check: {a} -> {b}: {why}; may be taken out if so on every target')
    bad = sorted(set(refs) - listed)
    for a, b in bad:
        print(f'{a} -> {b}: {" ".join(sorted(refs[a, b]))}', file=sys.stderr)
    if bad:
        print(f'layer_check: {len(bad)} references from a lower layer to an upper one '
              'without a reason in the list. '
              'Let the upper layer register a function instead (docs/design/02-structure.md 2.1).',
              file=sys.stderr)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
