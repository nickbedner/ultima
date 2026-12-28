"""Benchmark runner correctness tests; no dependency on native timings."""
import contextlib
import copy
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import benchmark_pipeline as bench


class PipelineTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.work = Path(self.temp.name)
        self.compiler = self.work / 'compiler'
        self.compiler.write_bytes(b'compiler fixture')
        self.source = self.work / 'source.ult'
        self.source.write_text('i64 main() { return 0; }\n')
        self.calls = []

    def fake_run(self, command, **kwargs):
        self.calls.append(command)
        mode = 'check' if '--check' in command else 'object' if '-c' in command else 'executable'
        cache = None
        status = None
        for option in ('--header-cache', '--object-cache'):
            if option in command:
                cache = Path(command[command.index(option) + 1]) / 'fixture.cache'
                status = 'hit' if cache.exists() else 'miss'
                cache.write_bytes(b'cache fixture')
        record = dict(version=1, kind='compile_profile', mode=mode, total_ms=2,
                      stages={name: dict(ms=0, calls=0) for name in bench.STAGES},
                      detail={name: dict(ms=0, calls=0) for name in bench.DETAIL}, arenas={})
        if status != 'hit' or '--object-cache' not in command:
            record['stages']['parse'] = dict(ms=1, calls=1)
        if '--object-cache' in command:
            record['object_cache'] = dict(status=status, stored=status == 'miss')
        stderr = json.dumps(record, separators=(',', ':')) + '\n'
        if '--header-cache' in command:
            stderr += ('Header token cache: 2 hits, 0 misses, 0 writes\n' if status == 'hit'
                       else 'Header token cache: 0 hits, 2 misses, 2 writes\n')
        if '-o' in command:
            Path(command[command.index('-o') + 1]).write_bytes(b'artifact')
        return subprocess.CompletedProcess(command, 0, '', stderr)

    def test_all_scenarios(self):
        with patch.object(bench.subprocess, 'run', side_effect=self.fake_run):
            for index, scenario in enumerate(bench.MODES):
                directory = self.work / str(index)
                profile = bench.sample(self.compiler, self.work, self.source, 'O2', scenario, directory, 1)
                self.assertFalse(directory.exists())
                self.assertGreaterEqual(profile['process_ms'], 0)
                if scenario == 'header-warm':
                    self.assertEqual(profile['header_cache']['hits'], 2)
                if scenario == 'object-hit':
                    self.assertEqual(profile['object_cache']['status'], 'hit')
        self.assertEqual(len(self.calls), 9)  # seven measured + two seed runs
        self.assertTrue(all('--no-token-dump' in cmd for cmd in self.calls))

    def test_bad_cache_status(self):
        def wrong_status(command, **kwargs):
            result = self.fake_run(command, **kwargs)
            return subprocess.CompletedProcess(
                command, 0, '', result.stderr.replace('"status":"miss"', '"status":"bypass"'))
        with patch.object(bench.subprocess, 'run', side_effect=wrong_status):
            with self.assertRaisesRegex(RuntimeError, 'Expected object cache miss'):
                bench.sample(self.compiler, self.work, self.source, 'O2', 'object-miss', self.work / 'bad', 1)

    def test_changed_cached_object(self):
        def corrupt_hit(command, **kwargs):
            result = self.fake_run(command, **kwargs)
            if '"status":"hit"' in result.stderr:
                Path(command[command.index('-o') + 1]).write_bytes(b'wrong')
            return result
        with patch.object(bench.subprocess, 'run', side_effect=corrupt_hit):
            with self.assertRaisesRegex(RuntimeError, 'Cached object differs'):
                bench.sample(self.compiler, self.work, self.source, 'O2', 'object-hit', self.work / 'bad', 1)

    def test_profile_errors(self):
        result = self.fake_run([str(self.compiler), '--check'])
        for stderr in ('', result.stderr * 2, result.stderr.replace('"total_ms":2', '"total_ms":-2')):
            with self.assertRaises(RuntimeError):
                bench.profile_record(stderr, 'check')
        with self.assertRaises(RuntimeError):
            bench.profile_record(result.stderr, 'object')

    def test_report_and_comparison(self):
        output = self.work / 'report.json'
        args = ['benchmark', str(self.compiler), '--baseline', str(self.compiler),
                '--workloads', 'tiny', 'math', '--repeats', '2', '--warmups', '1', '--output', str(output)]
        with patch.object(sys, 'argv', args), patch.object(bench.subprocess, 'run', side_effect=self.fake_run), contextlib.redirect_stdout(io.StringIO()):
            bench.main()
        report = json.loads(output.read_text())
        self.assertEqual(len(report['comparisons']), 12)
        self.assertEqual(len(report['results']), 24)  # tiny 5 + math 7, two compilers
        self.assertTrue(all(len(row['samples']) == 2 for row in report['results']))
        self.assertIn('lib/math.hult', report['inputs'])
        self.assertEqual(len(report['compilers']['baseline']['sha256']), 64)
        old = output.read_bytes()
        with patch.object(sys, 'argv', args), patch.object(bench.subprocess, 'run', side_effect=RuntimeError('failed')):
            with self.assertRaisesRegex(RuntimeError, 'failed'):
                bench.main()
        self.assertEqual(output.read_bytes(), old)

    def test_metric_comparison(self):
        a, b = bench.distribution([10, 12, 14]), bench.distribution([5, 6, 7])
        metric = bench.compare_metric(a, b)
        self.assertEqual(metric['speedup'], 2)
        self.assertEqual(metric['change_percent'], -50)
        self.assertFalse(metric['ranges_overlap'])
        self.assertTrue(bench.compare_metric(a, a)['ranges_overlap'])
        self.assertIsNone(bench.compare_metric(bench.distribution([0]), b)['speedup'])
        self.assertIsNone(bench.compare_metric(a, bench.distribution([0]))['speedup'])

    def test_saved_reports(self):
        saved = self.work / 'saved.json'
        args = ['benchmark', str(self.compiler), '--modes', 'check', '--workloads', 'tiny',
                '--repeats', '2', '--warmups', '0', '--output', str(saved)]
        with patch.object(sys, 'argv', args), patch.object(bench.subprocess, 'run', side_effect=self.fake_run), contextlib.redirect_stdout(io.StringIO()):
            bench.main()
        before = json.loads(saved.read_text())
        after = copy.deepcopy(before)
        for row in after['results']:
            for sample in row['samples']:
                sample['process_ms'] *= 2
            row['summary']['process_ms']['median'] = 999  # ignored on replay
        with contextlib.redirect_stdout(io.StringIO()):
            report = bench.compare_saved_reports(before, after)
        self.assertEqual(report['comparison_kind'], 'separate_runs')
        self.assertEqual(report['comparisons'][0]['speedup'], 0.5)
        self.assertIn('parse', report['comparisons'][0]['stages_ms'])
        self.assertIsNone(report['comparisons'][0]['stages_ms']['link']['speedup'])
        for key, value in [('level', 'O0'), ('inputs', {}), ('platform', 'other'), ('repeats', 3)]:
            wrong = copy.deepcopy(after)
            wrong[key] = value
            with self.assertRaisesRegex(ValueError, 'Incompatible saved reports'):
                bench.compare_saved_reports(before, wrong)
        wrong = copy.deepcopy(after)
        wrong['results'][0]['workload'] = 'math'
        with self.assertRaisesRegex(ValueError, 'identical workload'):
            bench.compare_saved_reports(before, wrong)
        wrong = copy.deepcopy(after)
        wrong['results'].append(wrong['results'][0])
        with self.assertRaisesRegex(ValueError, 'Duplicate workload'):
            bench.compare_saved_reports(before, wrong)
        wrong = copy.deepcopy(after)
        wrong['results'][0]['samples'].pop()
        with self.assertRaisesRegex(ValueError, 'sample count'):
            bench.compare_saved_reports(before, wrong)
        candidate = self.work / 'candidate.json'
        candidate.write_text(json.dumps(after))
        out = self.work / 'comparison.json'
        with patch.object(sys, 'argv', ['benchmark', '--compare-reports', str(saved), str(candidate), '--output', str(out)]), contextlib.redirect_stdout(io.StringIO()):
            bench.main()
        self.assertEqual(json.loads(out.read_text())['comparisons'][0]['speedup'], 0.5)
        previous = out.read_bytes()
        candidate.write_text(json.dumps(wrong))
        with patch.object(sys, 'argv', ['benchmark', '--compare-reports', str(saved), str(candidate), '--output', str(out)]):
            with self.assertRaises(ValueError):
                bench.main()
        self.assertEqual(out.read_bytes(), previous)
        with patch.object(sys, 'argv', ['benchmark', '--compare-reports', str(saved), str(candidate), '--output', str(saved)]), contextlib.redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit):
                bench.main()

    def test_distribution(self):
        self.assertEqual(bench.distribution([1, 2, 20]), dict(median=2, min=1, max=20, mad=1))


if __name__ == '__main__':
    unittest.main()
