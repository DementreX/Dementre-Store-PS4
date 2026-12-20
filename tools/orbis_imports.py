"""Resolve dynamic *names* against exactly the OpenOrbis stubs named by each ELF."""
import hashlib
import json
from pathlib import Path
import re
import subprocess


def symbols(table, *, undefined):
    result = set()
    for line in table.splitlines():
        # llvm-readelf --wide --dyn-syms has a nameless local entry at index 0.
        row = line.split()
        if not row or not re.fullmatch(r"[0-9]+:", row[0]):
            continue
        if row[0] == "0:" and row[-1] == "UND":
            continue
        if len(row) != 8:
            raise ValueError("Unrecognised dynamic symbol row")
        if (row[6] == "UND") == undefined and row[4] in ("GLOBAL", "WEAK"):
            result.add(row[7])
    if not result:
        raise ValueError("Empty dynamic symbol table")
    return result


def resolve(imports, exports):
    matched = {lib: sorted(imports.intersection(names)) for lib, names in exports.items()}
    unknown = imports.difference(*exports.values())
    if unknown:
        raise ValueError("Unresolved OpenOrbis imports: " + ", ".join(sorted(unknown)))
    shared = [name for name in imports if sum(name in names for names in exports.values()) > 1]
    if shared:
        raise ValueError("Multiple OpenOrbis providers: " + ", ".join(sorted(shared)))
    return matched


def write_report(sdk, elf, names, dynsym, output):
    if not names or len(set(names)) != len(names):
        raise ValueError("Missing or repeated ELF dependencies")
    exports = {}
    for name in names:
        if not re.fullmatch(r"lib(kernel|Sce[A-Za-z0-9_]+)\.so", name):
            raise ValueError("Unexpected module in Orbis target")
        table = subprocess.check_output(
            ["llvm-readelf-18", "--wide", "--dyn-syms", sdk / "lib" / name], text=True)
        exports[name] = symbols(table, undefined=False)
    required = symbols(dynsym, undefined=True)
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    image = Path(elf).read_bytes()
    executable = elf.with_name("eboot.bin").read_bytes()
    if commit.encode() not in image or commit.encode() not in executable:
        raise ValueError("Rebuild ELF and SELF for this Git commit")
    data = {
        "commit": commit,
        "elf_sha256": hashlib.sha256(image).hexdigest(),
        "self_sha256": hashlib.sha256(executable).hexdigest(),
        "target": elf.parent.name,
        "status": "BUILD ONLY",
        "firmware": {"12.00": "NOT TESTED", "12.02": "NOT TESTED"},
        "symbol_count": len(required),
        "imports_by_sdk_stub": resolve(required, exports),
    }
    output.write_text(json.dumps(data, sort_keys=True, indent=2) + "\n")
