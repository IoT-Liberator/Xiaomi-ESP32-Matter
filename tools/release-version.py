#!/usr/bin/env python3
"""Validate source/tag identity and monotonic OTA numbering; emit safe CI values."""
import argparse
from pathlib import Path
from release_policy import check_published_tags, repository_version

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('tag', nargs='?')
parser.add_argument('--defaults', action='store_true')
parser.add_argument('--published-tags', type=Path)
args = parser.parse_args()
try:
    version, number = repository_version()
    if args.defaults:
        if args.tag or args.published_tags:
            raise ValueError('--defaults cannot be combined with release arguments')
        print(version, number)
    else:
        if args.tag != 'v' + version:
            raise ValueError('Release tag must match PROJECT_VER in CMakeLists.txt')
        if args.published_tags:
            check_published_tags(version, args.published_tags.read_text().splitlines())
        print('RELEASE_VERSION=' + version)
        print('RELEASE_VERSION_NUMBER=' + str(number))
except ValueError as error:
    parser.error(str(error))
