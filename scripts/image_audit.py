"""Check an MK20DX256 flash image and matching ELF before upload."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import struct

from elftools.common.exceptions import ELFError
from elftools.elf.elffile import ELFFile

FLASH_END = 0x40000
RAM_START = 0x1FFF8000
RAM_END = 0x20008000
FLASH_CONFIG = bytes.fromhex("ffffffffffffffffffffffffdef9ffff")
SIM_MARKER = b"UOC_T32_SIMULATOR_DO_NOT_FLASH"  # Rejected in hardware images.
FLASH_WARNING = 16 * 1024
RAM_WARNING = 8 * 1024
STACK_RESERVE = 4 * 1024
ROOT = Path(__file__).resolve().parents[1]  # grid-firmware/
REPORT = ROOT / ".build/firmware-health.json"


def runtime_fingerprint(path):
    # LTO and DWARF metadata can change when PlatformIO relinks unchanged code.
    # Fingerprint allocated sections, including addresses and zero-fill size.
    digest = sha256()
    with path.open("rb") as stream:
        elf = ELFFile(stream)
        for section in elf.iter_sections():
            if section["sh_flags"] & 2:
                digest.update(section.name.encode() + b"\0")
                digest.update(struct.pack("<III", section["sh_addr"], section["sh_size"], section["sh_flags"]))
                if section["sh_type"] != "SHT_NOBITS":
                    digest.update(section.data())
    return digest.hexdigest()


def parse_hex(path):
    memory = {}
    base = 0
    eof = False
    for line_no, line in enumerate(path.read_text(encoding="ascii").splitlines(), 1):
        try:
            if not line.startswith(":") or eof:
                raise ValueError
            record = bytes.fromhex(line[1:])
            if len(record) < 5 or len(record) != record[0] + 5 or sum(record) & 255:
                raise ValueError
            size, address, kind = struct.unpack(">BHB", record[:4])
            payload = record[4:-1]
            if kind == 0:
                for offset, byte in enumerate(payload, address + base):
                    if not 0 <= offset < FLASH_END:
                        raise ValueError(f"Data at {offset:#010x} is outside MK20DX256 program flash")
                    if offset in memory:
                        raise ValueError(f"Duplicate data at {offset:#010x}")
                    memory[offset] = byte
            elif kind == 1 and size == 0 and address == 0:
                eof = True
            elif kind in (2, 4) and size == 2 and address == 0:
                base = int.from_bytes(payload, "big") << (4 if kind == 2 else 16)
            elif kind in (3, 5) and size == 4 and address == 0:
                continue  # The Cortex-M boots from the vector table at address zero.
            else:
                raise ValueError
        except ValueError as error:
            detail = str(error) or "malformed Intel HEX record or checksum"
            raise ValueError(f"HEX line {line_no}: {detail}") from error
    if not eof or not memory:
        raise ValueError("HEX is empty or lacks an end-of-file record")
    return memory


def validate_elf(path, image, report):
    with path.open("rb") as stream:
        elf = ELFFile(stream)
        if elf["e_machine"] != "EM_ARM" or elf.elfclass != 32 or not elf.little_endian:
            raise ValueError("ELF must contain 32-bit little-endian ARM code")
        if elf["e_type"] != "ET_EXEC":
            raise ValueError("ELF must be an executable")
        table = elf.get_section_by_name(".symtab")
        if table is None:
            raise ValueError("ELF symbol table is missing. Build an unstripped ELF to check RAM.")
        symbols = {symbol.name: symbol for symbol in table.iter_symbols()
                   if symbol.name and symbol["st_shndx"] != "SHN_UNDEF"}
        names = ("_ebss", "_estack", "_teensy_model_identifier")
        if any(name not in symbols for name in names):
            raise ValueError("ELF is missing Teensy RAM or model linker symbols")
        if symbols["_teensy_model_identifier"]["st_value"] != 0x21:
            raise ValueError("ELF linker model is not Teensy 3.1/3.2 (MK20DX256)")
        first_free = symbols["_ebss"]["st_value"]
        if not RAM_START <= first_free <= RAM_END or symbols["_estack"]["st_value"] != RAM_END:
            raise ValueError("ELF RAM boundaries do not match the Teensy 3.2 layout")
        if "sim_entry" in symbols or "sim_yield" in symbols:
            raise ValueError("This ELF contains simulator entry points. Build the hardware target.")
        ranges = [s for s in elf.iter_segments() if s["p_type"] == "PT_LOAD" and s["p_memsz"]]
        for segment in ranges:
            start = segment["p_vaddr"]
            end = start + segment["p_memsz"]
            if not (0 <= start < end <= FLASH_END or RAM_START <= start < end <= first_free):
                raise ValueError(f"ELF segment {start:#010x}–{end:#010x} is outside flash or static RAM")

        checked = set()
        for section in elf.iter_sections():
            if not section["sh_flags"] & 2 or section["sh_type"] == "SHT_NOBITS" or not section["sh_size"]:
                continue
            segment = next((s for s in ranges if s.section_in_segment(section)), None)
            if segment is None:
                raise ValueError(f"Allocated section {section.name} has no load segment")
            address = segment["p_paddr"] + section["sh_addr"] - segment["p_vaddr"]
            data = section.data()
            if address < 0 or address + len(data) > FLASH_END:
                raise ValueError(f"{section.name} loads outside program flash at {address:#010x}")
            for offset, byte in enumerate(data, address):
                if image.get(offset) != byte:
                    raise ValueError(f"HEX and ELF differ at {offset:#010x} in {section.name}")
                checked.add(offset)
        extra = next((offset for offset, byte in image.items()
                      if offset not in checked and byte != 0xFF), None)
        if extra is not None:
            raise ValueError(f"HEX contains unexpected data at {extra:#010x}")

        report["static_ram"] = first_free - RAM_START
        report["static_free"] = RAM_END - first_free
        report["ram_objects"] = sorted((
            {"name": name, "bytes": s["st_size"]}
            for name, s in symbols.items()
            if s["st_info"]["type"] == "STT_OBJECT" and s["st_size"] > 0
            and RAM_START <= s["st_value"] < first_free
        ), key=lambda entry: entry["bytes"], reverse=True)[:6]
        if report["static_free"] < STACK_RESERVE:
            report["errors"].append(f"Static RAM leaves less than the {STACK_RESERVE // 1024} KiB stack reserve")
        elif report["static_free"] < RAM_WARNING:
            report["warnings"].append(f"Only {report['static_free']:,} bytes remain for the heap and stack")


def audit(hex_path, elf_path=None):
    report = {
        "image": hex_path.name, "errors": [], "warnings": [],
        "flash_limit": FLASH_END, "ram_limit": RAM_END - RAM_START,
    }
    try:
        image = parse_hex(hex_path)
        report["sha256"] = sha256(hex_path.read_bytes()).hexdigest()
        report["flash_used"] = max(image) + 1
        report["flash_free"] = FLASH_END - report["flash_used"]
        if report["flash_free"] < FLASH_WARNING:
            report["warnings"].append(f"Only {report['flash_free']:,} bytes remain below the flash limit")
        if bytes(image.get(i, 0xFF) for i in range(report["flash_used"])).find(SIM_MARKER) >= 0:
            report["errors"].append("Simulator image identified in the hardware check. Do not upload this HEX.")
        stack, reset = struct.unpack("<II", bytes(image.get(i, 0xFF) for i in range(8)))
        if any(i not in image for i in range(8)) or stack != RAM_END:
            report["errors"].append(f"Invalid initial stack pointer {stack:#010x}. Expected {RAM_END:#010x}.")
        handler = reset & ~1
        if not reset & 1 or handler < 8 or handler >= FLASH_END - 1 or not all(i in image for i in (handler, handler + 1)):
            report["errors"].append(f"Invalid Thumb reset vector {reset:#010x}")
        config = bytes(image.get(i, 0xFF) for i in range(0x400, 0x410))
        if config != FLASH_CONFIG or any(i not in image for i in range(0x400, 0x410)):
            report["errors"].append(
                f"Flash protection/security bytes at 0x400–0x40f differ from Teensyduino ({config.hex()})")
        if elf_path:
            report["elf_sha256"] = sha256(elf_path.read_bytes()).hexdigest()
            validate_elf(elf_path, image, report)
            report["runtime_sha256"] = runtime_fingerprint(elf_path)
        else:
            report["warnings"].append("Supply a matching ELF for SRAM and model checks")
    except (OSError, ValueError, ELFError, struct.error) as error:
        report["errors"].append(str(error))
    return report


def publish(path, report):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps(report, indent=2) + "\n")
    temporary.replace(path)


def print_report(report):
    status = "FAIL" if report["errors"] else "WARN" if report["warnings"] else "PASS"
    print(f"Preflight {status} — {report['image']}")
    if "flash_used" in report:
        print(f"  Flash span {report['flash_used']:,} / {FLASH_END:,} bytes. Headroom {report['flash_free']:,} bytes.")
    if "static_ram" in report:
        print(f"  Static RAM {report['static_ram']:,} / {RAM_END - RAM_START:,} bytes. Heap + stack {report['static_free']:,} bytes.")
    for label, messages in (("ERROR", report["errors"]), ("WARN", report["warnings"])):
        for message in messages:
            print(f"  {label} {message}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("hex", type=Path)
    parser.add_argument("--elf", type=Path)
    parser.add_argument("--json", type=Path, help="write the machine-readable report here")
    args = parser.parse_args()
    report = audit(args.hex, args.elf)
    print_report(report)
    if args.json:
        publish(args.json, report)
    return 1 if report["errors"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
