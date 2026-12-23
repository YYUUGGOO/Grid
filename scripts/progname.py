Import("env")

from pathlib import Path

PROJECT = Path(env.subst("$PROJECT_DIR"))


def get_git_rev():
    # UPSTREAM_REVISION pins the upstream source this firmware was built from.
    return (PROJECT / "UPSTREAM_REVISION").read_text().strip()[:7]


def get_version():
    with open(PROJECT / "src/OC_version.h") as file:
        last_line = file.readlines()[-1].strip().replace('"', '')

    return last_line


version = get_version()
git_rev = get_git_rev()
extras = ""
env.Append(BUILD_FLAGS=[f'-DOC_BUILD_TAG=\\"{git_rev}\\"'])

build_flags = env.ParseFlags(env['BUILD_FLAGS'])
defines = build_flags.get("CPPDEFINES")
for item in defines:
    if item[0] == 'OC_VERSION_EXTRA':
        extras += item[1].strip('"')

if "USB_AUDIO" in defines:
    extras += "+audio"
if "USB_MTPDISK" in defines:
    extras += "+MTP"
if "VOR" in defines:
    extras += "+VOR"
if "FLIP_180" in defines:
    extras += "_flipped"

env.Replace(PROGNAME=f"o_C-phazerville-{version}{extras}-{git_rev}")
