#!/usr/bin/env python3
"""Fail when a requested Kconfig assignment is not the effective value of the build.

Kconfig silently ignores an unknown or renamed option, and silently overrides one whose
dependencies are not met. Every assignment in the requested fragments must therefore appear
with the same value in the configuration the build actually used.
"""
import argparse
from pathlib import Path
import re

ASSIGNMENT = re.compile(r'(CONFIG_[A-Za-z0-9_]+)=(.*)\Z')
UNSET = re.compile(r'# (CONFIG_[A-Za-z0-9_]+) is not set\Z')


def parse(text):
    """Map every option of a Kconfig fragment to its value; an unset bool is 'n'."""
    values = {}
    for line in text.splitlines():
        line = line.strip()
        match = ASSIGNMENT.match(line)
        if match:
            values[match.group(1)] = match.group(2)
            continue
        match = UNSET.match(line)
        if match:
            values[match.group(1)] = 'n'
    return values


# Options the firmware cannot work without, whatever the fragments ask: each with its reason.
REQUIRED = {
    'CONFIG_MBEDTLS_GCM_SUPPORT_NON_AES_CIPHER': ('y', 'without it AES-CCM fails through PSA with '
                                                  'hardware AES, and so does every Matter session'),
}


def required(effective):
    """Problems as text lines: a required option that is not effective with its value."""
    return [f'{name}={value} is required ({why}); effective value is {effective.get(name, "absent")}'
            for name, (value, why) in REQUIRED.items() if effective.get(name) != value]


def normal(value):
    try:
        return str(int(value, 0))
    except ValueError:
        return value


def mismatches(requested, effective):
    """Problems as text lines; later requested fragments have already overridden earlier ones."""
    problems = []
    for name, value in requested.items():
        if name not in effective:
            problems.append(f'{name}={value}: not in the effective configuration (unknown name or unmet dependency)')
        elif normal(effective[name]) != normal(value):
            problems.append(f'{name}={value}: effective value is {effective[name]}')
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('effective', type=Path, help='sdkconfig used by the build')
    parser.add_argument('requested', type=Path, nargs='+', help='requested fragments, in order of application')
    parser.add_argument('--report-only', action='store_true', help='print problems without failing')
    args = parser.parse_args()
    requested = {}
    for fragment in args.requested:
        requested.update(parse(fragment.read_text()))
    effective = parse(args.effective.read_text())
    problems = mismatches(requested, effective) + required(effective)
    for problem in problems:
        print('sdkconfig: ' + problem)
    if problems and not args.report_only:
        raise SystemExit(f'{len(problems)} requested option(s) are not effective')
    print(f'sdkconfig: {len(requested) - len(problems)} of {len(requested)} requested options are effective')


if __name__ == '__main__':
    main()
