# Run the same audit from PlatformIO builds and immediately before upload.
Import("env")

from pathlib import Path
import sys

project = Path(env.subst("$PROJECT_DIR"))
sys.path.insert(0, str(project / "scripts"))
from image_audit import REPORT, audit, print_report, publish


def verify(source, target, env):
    build = Path(env.subst("$BUILD_DIR"))
    name = env.subst("$PROGNAME")
    report = audit(build / (name + ".hex"), build / (name + ".elf"))
    publish(REPORT, report)
    print_report(report)
    return bool(report["errors"])


env.AddPostAction("$BUILD_DIR/${PROGNAME}.hex", verify)
env.AddCustomTarget("preflight", "$BUILD_DIR/${PROGNAME}.hex", verify,
                    title="Firmware preflight", description="Verify HEX, ELF and memory layout")
env.AddPreAction("upload", verify)
