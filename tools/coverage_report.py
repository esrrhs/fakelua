#!/usr/bin/env python3
"""Report all Linux/GCC-owned implementation and public header lines for FakeLua.

Run after a USE_COV=ON build and test run. gcovr scans .gcno as well as .gcda
so unexecuted owned translation units stay in the denominator. Emits a
line-only Cobertura XML verified against the physical-line gate so Codecov
badges and CI report the exact same metric.
"""
import argparse
import json
import os
import subprocess
import sys
import xml.etree.ElementTree as ET
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from coverage_blocks import block_hits, merge_observed

ROOT = Path(__file__).resolve().parents[1]


def publish_line_only_cobertura(path, physical):
    """Rewrite the Cobertura upload so Codecov reports the CI line metric.

    gcovr marks executed lines with partially taken C++ branches (exception
    paths of std::string/std::vector, implicit destructors, short-circuit
    conditions) as branch="true" with <conditions>. Codecov counts such lines
    as partials and its badge uses hits / total, excluding partials, which is
    far below the owned-library physical line coverage enforced by --check.
    Drop every branch record and keep only line hits, then verify that the
    class-level lines are exactly the gate's physical lines.
    """
    head = path.read_bytes().split(b'<coverage', 1)[0]
    tree = ET.parse(path)
    root = tree.getroot()
    for parent in root.iter():
        for child in list(parent):
            if child.tag == 'conditions':
                parent.remove(child)
    for line in root.iter('line'):
        line.attrib.pop('condition-coverage', None)
        line.set('branch', 'false')
    for element in root.iter():
        if 'branch-rate' in element.attrib:
            element.set('branch-rate', '0')
        for name in ('branches-covered', 'branches-valid'):
            if name in element.attrib:
                element.set(name, '0')
    files = {}
    for cls in root.iter('class'):
        lines = files.setdefault(cls.get('filename'), {})
        for line in cls.findall('lines/line'):
            number = str(int(line.get('number')))
            lines[number] = max(lines.get(number, 0), int(line.get('hits')))
    expected = {name: {n: c > 0 for n, c in rows.items()} for name, rows in physical.items()}
    actual = {name: {n: c > 0 for n, c in rows.items()} for name, rows in files.items()}
    if actual != expected:
        raise SystemExit('Cobertura class lines differ from the owned physical-line gate')
    covered = sum(hit for rows in actual.values() for hit in rows.values())
    total = sum(len(rows) for rows in actual.values())
    if (int(root.get('lines-covered')), int(root.get('lines-valid'))) != (covered, total):
        raise SystemExit('Cobertura lines-covered/lines-valid differ from the owned physical-line gate')
    body = ET.tostring(root, encoding='UTF-8')
    path.write_bytes(head + body + b'\n')
    return covered, total


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--build-dir', default='build')
    p.add_argument('--output', default='reports/coverage/current')
    p.add_argument('--gcovr', default='gcovr')
    p.add_argument('--gcov', default=os.environ.get('GCOV', 'gcov'))
    p.add_argument('--min-line-percent', type=float, default=95.0,
                   help='minimum owned-library physical line coverage percent for --check')
    p.add_argument('--check', action='store_true', help='fail below the line coverage threshold')
    a = p.parse_args()

    build = (ROOT / a.build_dir).resolve()
    out = (ROOT / a.output).resolve()
    out.mkdir(parents=True, exist_ok=True)

    cache = (build / 'CMakeCache.txt').read_text()
    if 'USE_COV:BOOL=ON' not in cache.splitlines():
        raise SystemExit('Coverage scope requires USE_COV:BOOL=ON')

    cc_path = build / 'compile_commands.json'
    if cc_path.exists():
        commands = json.loads(cc_path.read_text())
        for c in commands:
            source = Path(c['file']).resolve()
            if (source.is_relative_to(ROOT / 'src') or source.is_relative_to(ROOT / 'libs')):
                cmd_str = c.get('command', '')
                if '-fprofile-arcs' not in cmd_str and '--coverage' not in cmd_str:
                    raise SystemExit('Uninstrumented owned source: ' + c['file'])

    scan_dirs = [str(build / d) for d in ('src', 'libs', 'cmd', 'test') if (build / d).is_dir()]
    if not scan_dirs:
        raise SystemExit('No instrumented build subdirectories found under ' + str(build))

    # No function/line exclusion markers; third-party deps, tests, and generated
    # JIT temp files are excluded by the root source filters and scan dirs.
    cmd = [
        a.gcovr, '--root', str(ROOT), '--gcov-executable', a.gcov,
        '--filter', r'^src/', '--filter', r'^include/', '--filter', r'^libs/',
        '--merge-lines', '--merge-mode-functions=separate',
        '--exclude-pattern-prefix', 'NO_COVERAGE_EXCLUSION_MARKERS_ALLOWED',
        '--gcov-ignore-errors=all', '--gcov-ignore-parse-errors=all',
        '--json', str(out / 'gcovr-original.json'),
        '--json-summary', str(out / 'summary.json'),
        '--xml', str(out / 'cobertura.xml'),
        '--html-details', str(out / 'index.html'),
        '--txt', str(out / 'coverage.txt'),
        *scan_dirs,
    ]
    (out / 'command.json').write_text(json.dumps(cmd, indent=2) + '\n')
    subprocess.run(cmd, cwd=ROOT, check=True)
    (out / 'gcovr-original-summary.json').write_bytes((out / 'summary.json').read_bytes())

    report = json.loads((out / 'gcovr-original.json').read_text())
    # GCC 14 block line table can associate a hit block with several source
    # locations while gcov renders its count only at the final location.
    # Recover only unambiguous actual block/location hits; never function hits.
    observations, proofs, ambiguous = {}, [], 0
    notes = sorted([
        *(build / 'src').rglob('*.gcno'),
        *((build / 'libs').rglob('*.gcno') if (build / 'libs').is_dir() else []),
    ])

    def read_blocks(path):
        hits, evidence, skipped = block_hits(path, a.gcov, ROOT)
        for row in evidence:
            row['notes'] = str(path.relative_to(build))
        return hits, evidence, skipped

    with ThreadPoolExecutor(max_workers=min(4, os.cpu_count() or 2)) as pool:
        for hits, evidence, skipped in pool.map(read_blocks, notes):
            for key, count in hits.items():
                observations[key] = max(observations.get(key, 0), count)
            proofs.extend(evidence)
            ambiguous += skipped

    changes = merge_observed(report, observations)
    (out / 'block-location-proof.json').write_text(json.dumps(
        {'changed_zero_lines': changes, 'observed_blocks': proofs,
         'ambiguous_block_observations_skipped': ambiguous}, indent=2) + '\n')

    normalized = out / 'block-union-input.json'
    normalized.write_text(json.dumps(report) + '\n')
    render = cmd[:cmd.index(scan_dirs[0])]
    render[render.index(str(out / 'gcovr-original.json'))] = str(out / 'coverage.json')
    render += ['--json-add-tracefile', str(normalized)]
    (out / 'render-command.json').write_text(json.dumps(render, indent=2) + '\n')
    subprocess.run(render, cwd=ROOT, check=True)

    report = json.loads((out / 'coverage.json').read_text())
    physical = {}
    for f in report['files']:
        per_line = {}
        for line in f['lines']:
            if line.get('gcovr/noncode', False):
                continue
            number = str(line['line_number'])
            per_line[number] = per_line.get(number, 0) + line['count']
        physical[f['file']] = per_line
    (out / 'physical-lines.json').write_text(json.dumps(physical, indent=2) + '\n')

    total = sum(len(lines) for lines in physical.values())
    covered = sum(count > 0 for lines in physical.values() for count in lines.values())
    summary = json.loads((out / 'summary.json').read_text())
    if (covered, total) != (summary['line_covered'], summary['line_total']):
        raise SystemExit('Raw JSON physical-line union and gcovr summary disagree')
    pct = 100.0 * covered / total if total else 0.0
    print(f'Owned executable lines: {covered}/{total} = {pct:.4f}% (recovered {len(changes)} block lines)')

    hotspots = sorted(((sum(count == 0 for count in lines.values()), len(lines), name)
                       for name, lines in physical.items()), reverse=True)
    (out / 'hotspots.json').write_text(json.dumps(hotspots, indent=2) + '\n')

    versions = {}
    for name, executable in [('gcovr', a.gcovr), ('gcov', a.gcov)]:
        versions[name] = subprocess.check_output([executable, '--version'], text=True)
    (out / 'tool-versions.json').write_text(json.dumps(versions, indent=2) + '\n')

    # Align the Codecov upload with the gate above; the gate itself is unchanged.
    publish_line_only_cobertura(out / 'cobertura.xml', physical)

    if a.check and (total == 0 or covered * 100.0 < total * a.min_line_percent):
        print(f'{a.min_line_percent:.1f}% line coverage target NOT achieved ({pct:.2f}%)', file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
