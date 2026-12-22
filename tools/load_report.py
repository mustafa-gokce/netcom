"""Summarise the lines a load run prints and write the chart CSV of its measured values.

    python3 tools/load_report.py [REPORT ...] [--study NAME] [--chart FILE] [--metric NAME ...] [--summary FILE]
    python3 tools/load_report.py --self-test

REPORT is the output of tools/run_load_test.sh or run_load_test.ps1, - or no argument reads standard input. Several
files (for example one per run) are merged. Lines that start with one of the three words below are read as CSV, every
other line (progress, the invariant lines of the studies in their own words) is ignored:

    invariant,STUDY,NAME,ok|FAILED,DETAIL     a property that must hold, DETAIL may contain commas
    measured,STUDY,CASE,METRIC,VALUE,UNIT     one measurement, CASE is - or KEY=VALUE pairs joined by ;
    machine,KEY,VALUE                         where the numbers come from: host, cores, compiler, build type

A measurement that occurs more than once (repeated runs) is reported as its median with the minimum, the maximum and
the number of runs. Numbers are never compared across machines: the summary prints the machine first, and two reports
that give one machine key two values are a problem. --chart FILE writes one row per study and case with the median of
every metric, the case keys become columns, for example for a ledger run with --metric throughput
--metric p99_latency:

    study,shards,workers,synchronous,size,throughput,p99_latency

--metric limits the columns to the named metrics, --study the report to one study. The exit code is 1 when an
invariant failed, when a line is malformed, when the machine values disagree or when the input (of the study) has no
invariant and no measured line.
"""

import argparse
import contextlib
import io
import math
import statistics
import sys

# first words of the lines that are read
INVARIANT_LINE = 'invariant'
MEASURED_LINE = 'measured'
MACHINE_LINE = 'machine'

# the values of the invariant column for a passed and a failed check
INVARIANT_OK = 'ok'
INVARIANT_FAILED = 'FAILED'

# separators inside the CASE column
CASE_SEPARATOR = ';'
CASE_ASSIGNMENT = '='

# CASE of a measurement without parameters
NO_CASE = '-'

# number of fields of the line types, the invariant line has a free text field at the end
INVARIANT_FIELDS = 4
MEASURED_FIELDS = 6
MACHINE_FIELDS = 3


class Report:
    """The invariants, measurements and machine values of one or more load runs."""

    def __init__(self):
        self.invariants = []  # (study, name, passed, detail) in input order
        self.measurements = {}  # (study, case, metric) -> {'values': [float], 'unit': str}
        self.machine = {}  # key -> value of the first line with the key
        self.problems = []  # texts of malformed lines and disagreeing machine values

    def add_line(self, source, number, line):
        """Read one line, a malformed line is recorded as a problem."""
        text = line.strip()
        word = text.split(',', 1)[0]
        if word not in (INVARIANT_LINE, MEASURED_LINE, MACHINE_LINE):
            return
        location = '%s:%d' % (source, number)
        if word == INVARIANT_LINE:
            fields = text.split(',', INVARIANT_FIELDS)
            if len(fields) < INVARIANT_FIELDS or not all(fields[1:3]) or fields[3] not in (INVARIANT_OK,
                                                                                           INVARIANT_FAILED):
                self.problems.append('%s: invariant line needs invariant,STUDY,NAME,ok|FAILED[,DETAIL]' % location)
                return
            detail = fields[4] if len(fields) > INVARIANT_FIELDS else ''
            self.invariants.append((fields[1], fields[2], fields[3] == INVARIANT_OK, detail))
        elif word == MEASURED_LINE:
            fields = text.split(',')
            if len(fields) != MEASURED_FIELDS or not all(fields[1:5]):
                self.problems.append('%s: measured line needs measured,STUDY,CASE,METRIC,VALUE,UNIT' % location)
                return
            try:
                value = float(fields[4])
            except ValueError:
                value = math.nan
            if not math.isfinite(value):
                self.problems.append('%s: "%s" is not a finite number' % (location, fields[4]))
                return
            entry = self.measurements.setdefault((fields[1], fields[2], fields[3]), {'values': [], 'unit': fields[5]})
            if entry['unit'] != fields[5]:
                self.problems.append('%s: %s is measured in %s and %s' % (location, fields[3], entry['unit'],
                                                                          fields[5]))
                return
            entry['values'].append(value)
        else:
            fields = text.split(',', MACHINE_FIELDS - 1)
            if len(fields) != MACHINE_FIELDS or not fields[1]:
                self.problems.append('%s: machine line needs machine,KEY,VALUE' % location)
                return
            value = self.machine.setdefault(fields[1], fields[2])
            if value != fields[2]:
                self.problems.append('%s: the machine %s is %s here and %s before, two machines cannot be compared'
                                     % (location, fields[1], fields[2], value))

    def read(self, source, lines):
        """Read the lines of one input."""
        for number, line in enumerate(lines, 1):
            self.add_line(source, number, line)


def parse_case(case):
    """Return the KEY=VALUE pairs of a CASE as a dictionary, a text without = is the key 'case'."""
    if case == NO_CASE or not case:
        return {}
    pairs = {}
    for part in case.split(CASE_SEPARATOR):
        key, separator, value = part.partition(CASE_ASSIGNMENT)
        if separator:
            pairs[key.strip()] = value.strip()
        else:
            pairs['case'] = part.strip()
    return pairs


def get_sort_key(text):
    """Return a key that sorts numbers by value and everything else after them by text."""
    try:
        return (0, float(text), '')
    except ValueError:
        return (1, 0.0, text)


def format_number(value):
    """Return a number without trailing zeros, with up to three decimals."""
    text = '%.3f' % value
    if '.' in text:
        text = text.rstrip('0').rstrip('.')
    return text


def get_cases(report, study):
    """Return the cases of a study in a stable order, numbers by value."""
    cases = {case for (entry_study, case, _) in report.measurements if entry_study == study}

    def get_case_key(case):
        """Return the sort key of a case, its values by key with numbers by value."""
        pairs = sorted(parse_case(case).items())
        return [(key, get_sort_key(value)) for key, value in pairs] + [(case, (1, 0.0, case))]

    return sorted(cases, key=get_case_key)


def get_studies(report, study_filter):
    """Return the studies of the report in the order of their names, restricted to one when given."""
    studies = {study for study, _, _ in report.measurements} | {study for study, _, _, _ in report.invariants}
    if study_filter is not None:
        studies &= {study_filter}
    return sorted(studies)


def format_summary(report, study_filter=None):
    """Return the lines of the summary."""
    lines = ['Load report']

    # machine
    if report.machine:
        lines.append('machine: ' + ', '.join('%s=%s' % (key, value) for key, value in report.machine.items()))
    else:
        lines.append('machine: not reported')
    lines.append('numbers are never compared across machines')

    # invariants
    studies = get_studies(report, study_filter)
    invariants = [entry for entry in report.invariants if study_filter is None or entry[0] == study_filter]
    failed = [entry for entry in invariants if not entry[2]]
    lines.append('')
    lines.append('invariants: %d checked, %d passed, %d failed' % (len(invariants), len(invariants) - len(failed),
                                                                   len(failed)))
    for study, name, _, detail in failed:
        lines.append('  FAILED %s %s %s' % (study, name, detail))

    # measurements by study and case
    for study in studies:
        lines.append('')
        lines.append('study %s' % study)
        for case in get_cases(report, study):
            lines.append('  case %s' % case)
            for (entry_study, entry_case, metric) in sorted(report.measurements):
                if entry_study != study or entry_case != case:
                    continue
                entry = report.measurements[(entry_study, entry_case, metric)]
                values = entry['values']
                text = '%s %s' % (format_number(statistics.median(values)), entry['unit'])
                if len(values) > 1:
                    text += '  (median of %d runs, %s to %s)' % (len(values), format_number(min(values)),
                                                                 format_number(max(values)))
                lines.append('    %-24s %s' % (metric, text))
    for problem in report.problems:
        lines.append('problem: %s' % problem)
    return lines


def format_chart(report, study_filter=None, metrics=None):
    """Return the lines of the chart CSV: study, the case keys, then the median of every metric."""
    studies = get_studies(report, study_filter)
    rows = []
    keys = []
    columns = []
    for study in studies:
        for case in get_cases(report, study):
            pairs = parse_case(case)
            values = {}
            for (entry_study, entry_case, metric), entry in report.measurements.items():
                if entry_study == study and entry_case == case and (metrics is None or metric in metrics):
                    values[metric] = statistics.median(entry['values'])
                    if metric not in columns:
                        columns.append(metric)
            for key in pairs:
                if key not in keys:
                    keys.append(key)
            rows.append((study, pairs, values))
    if metrics is not None:
        columns = [metric for metric in metrics if metric in columns]
    else:
        columns.sort()

    # one line per row, a missing value is empty
    lines = [','.join(['study'] + keys + columns)]
    for study, pairs, values in rows:
        lines.append(','.join([study] + [pairs.get(key, '') for key in keys]
                              + [format_number(values[metric]) if metric in values else '' for metric in columns]))
    return lines


# a ledger run with three runs of one size and a line of progress, and an arena line
SELF_TEST_REPORT = '''build/netcom_ledger_server started
machine,host,build-machine
machine,cores,20
machine,compiler,GCC 13.3.0
invariant,ledger,money conserved,ok,sum 1000000 before and after
invariant,ledger,no lost transfer,ok,2000 of 2000
invariant,ledger,audit chain,ok,hash chain verified, 2000 records
measured,ledger,shards=1;workers=1,throughput,5000,transfers/s
measured,ledger,shards=1;workers=1,p99_latency,2.5,ms
measured,ledger,shards=1;workers=4,throughput,12000,transfers/s
measured,ledger,shards=1;workers=4,p99_latency,9.25,ms
measured,ledger,shards=2;workers=4,throughput,20000,transfers/s
measured,ledger,shards=1;workers=10,throughput,13000,transfers/s
progress 90 percent
measured,ledger,shards=1;workers=4,throughput,12400,transfers/s
measured,ledger,shards=1;workers=4,throughput,11800,transfers/s
measured,arena,bots=200,tick_p99,1.5,ms
'''


def self_test():
    """Check the parser, the medians, the ordering, the chart and the exit conditions, return the exit code."""
    failures = []

    # summary of a report with repeated runs
    report = Report()
    report.read('fixture', SELF_TEST_REPORT.splitlines())
    summary = '\n'.join(format_summary(report))
    for part in ('machine: host=build-machine, cores=20, compiler=GCC 13.3.0',
                 'invariants: 3 checked, 3 passed, 0 failed',
                 'study arena', '    tick_p99                 1.5 ms', 'study ledger',
                 '    throughput               12000 transfers/s  (median of 3 runs, 11800 to 12400)',
                 '    p99_latency              9.25 ms'):
        if part not in summary:
            failures.append('summary lacks "%s":\n%s' % (part, summary))
    if report.problems:
        failures.append('problems in a good report: %s' % report.problems)

    # numbers sort by value, not by text: workers 10 after workers 4
    if summary.index('case shards=1;workers=4') > summary.index('case shards=1;workers=10'):
        failures.append('cases are not sorted by number')

    # chart with all metrics, with one metric and for one study
    expected = ['study,bots,shards,workers,p99_latency,throughput,tick_p99',
                'arena,200,,,,,1.5',
                'ledger,,1,1,2.5,5000,',
                'ledger,,1,4,9.25,12000,',
                'ledger,,1,10,,13000,',
                'ledger,,2,4,,20000,']
    if format_chart(report) != expected:
        failures.append('chart: %s' % format_chart(report))
    if format_chart(report, 'ledger', ['throughput']) != ['study,shards,workers,throughput', 'ledger,1,1,5000',
                                                          'ledger,1,4,12000', 'ledger,1,10,13000',
                                                          'ledger,2,4,20000']:
        failures.append('chart of one metric: %s' % format_chart(report, 'ledger', ['throughput']))

    # a failed invariant, malformed lines and the machine values of a second machine
    bad = Report()
    bad.read('bad', ['invariant,jobq,no job twice,FAILED,job 17 ran twice, on worker 2',
                     'measured,jobq,-,rate,fast,jobs/s', 'measured,jobq,-,rate', 'machine,cores', 'invariant,jobq',
                     'invariant,jobq,queue bound,passed', 'measured,jobq,-,rate,nan,jobs/s',
                     'measured,jobq,-,rate,5,jobs/s', 'measured,jobq,-,rate,5000,jobs/ms', 'machine,cores,8',
                     'machine,cores,20'])
    summary = '\n'.join(format_summary(bad))
    if 'invariants: 1 checked, 0 passed, 1 failed' not in summary or 'FAILED jobq no job twice job 17 ran twice, on ' \
            'worker 2' not in summary:
        failures.append('failed invariant is not reported:\n%s' % summary)
    if len(bad.problems) != 8 or 'bad:11: the machine cores is 20 here and 8 before' not in bad.problems[-1]:
        failures.append('%d problems instead of 8: %s' % (len(bad.problems), bad.problems))

    # the exit code
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        failed_code = run_report([('test', ['invariant,x,y,FAILED,'])], None, None, None, None)
        empty_code = run_report([('test', [])], None, None, None, None)
        good_code = run_report([('test', ['invariant,x,y,ok,fine'])], None, None, None, None)
        other_study_code = run_report([('test', ['invariant,x,y,ok,fine'])], 'z', None, None, None)
    if (failed_code, empty_code, good_code, other_study_code) != (1, 1, 0, 1):
        codes = (failed_code, empty_code, good_code, other_study_code)
        failures.append('exit codes %s instead of (1, 1, 0, 1)' % (codes,))

    # notify the user
    for failure in failures:
        print('self-test failed: %s' % failure)
    if failures:
        return 1
    print('self-test passed')
    return 0


def run_report(inputs, study, chart_path, metrics, summary_path):
    """Build the report from (source, lines) inputs, write the outputs and return the exit code."""
    report = Report()
    for source, lines in inputs:
        report.read(source, lines)
    summary = format_summary(report, study)
    if summary_path is None:
        for line in summary:
            print(line)
    else:
        with open(summary_path, 'w', encoding='utf-8', newline='\n') as output:
            output.write('\n'.join(summary) + '\n')
    if chart_path is not None:
        with open(chart_path, 'w', encoding='utf-8', newline='\n') as output:
            output.write('\n'.join(format_chart(report, study, metrics)) + '\n')
    if not get_studies(report, study):
        print('no invariant and no measured line%s found' % ('' if study is None else ' of the study %s' % study),
              file=sys.stderr)
        return 1
    if report.problems or any(not entry[2] for entry in report.invariants if study is None or entry[0] == study):
        return 1
    return 0


def main():
    """Read the reports and write the summary and the chart, return the exit code."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('report', nargs='*',
                        help='output of a load run, several are merged, - for standard input (default -)')
    parser.add_argument('--study', default=None, help='report only this study (default all)')
    parser.add_argument('--chart', default=None, metavar='FILE', help='write the chart CSV to this file (default none)')
    parser.add_argument('--metric', action='append', default=None,
                        help='chart only this metric, repeatable (default every metric)')
    parser.add_argument('--summary', default=None, metavar='FILE',
                        help='write the summary to this file (default standard output)')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks and exit')
    arguments = parser.parse_args()
    if arguments.self_test:
        return self_test()

    # read every input
    inputs = []
    for path in arguments.report or ['-']:
        try:
            if path == '-':
                inputs.append(('stdin', sys.stdin.read().splitlines()))
            else:
                with open(path, encoding='utf-8', errors='replace') as report:
                    inputs.append((path, report.read().splitlines()))
        except OSError as error:
            print('cannot read %s: %s' % (path, error.strerror), file=sys.stderr)
            return 1
    return run_report(inputs, arguments.study, arguments.chart, arguments.metric, arguments.summary)


if __name__ == '__main__':
    sys.exit(main())
