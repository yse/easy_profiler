#!/usr/bin/env python3
"""Print one version's section of CHANGELOG.md.

The release workflow uses this to build the GitHub release body, so nobody
copies the changelog by hand. The section must be present and nonempty.
On a release tag, its heading must also contain a valid calendar date.
"""

import argparse
from datetime import date
import re
import sys


def find_section(text, version):
    """Return the body under '## <version>', or raise ValueError."""
    heading = re.compile(
        r"^##[ \t]+" + re.escape(version) + r"(?P<rest>[ \t].*)?$",
        re.MULTILINE,
    )
    match = heading.search(text)
    if match is None:
        raise ValueError("CHANGELOG.md has no '## {}' section".format(version))

    following = re.compile(r"^## ", re.MULTILINE).search(text, match.end())
    end = following.start() if following else len(text)

    return text[match.end():end].strip("\n"), (match.group("rest") or "").strip()


def has_release_date(heading_rest):
    match = re.fullmatch(r"[-—]\s+([0-9]{4}-[0-9]{2}-[0-9]{2})", heading_rest)
    if not match:
        return False
    try:
        date.fromisoformat(match.group(1))
    except ValueError:
        return False
    return True


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version", help="version to extract, for example 3.0.0")
    parser.add_argument("changelog", help="path to CHANGELOG.md")
    parser.add_argument(
        "--require-released",
        action="store_true",
        help="require a YYYY-MM-DD release date in the heading (use on a tag)",
    )
    args = parser.parse_args(argv)

    with open(args.changelog, "r", encoding="utf-8") as handle:
        text = handle.read()

    try:
        body, heading_rest = find_section(text, args.version)
    except ValueError as error:
        print(str(error), file=sys.stderr)
        return 1

    if not body.strip():
        print(
            "the '## {}' section of CHANGELOG.md is empty".format(args.version),
            file=sys.stderr,
        )
        return 1

    if args.require_released and not has_release_date(heading_rest):
        print(
            "expected '## {} — YYYY-MM-DD' with a valid release date".format(args.version),
            file=sys.stderr,
        )
        return 1

    sys.stdout.write(body + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
