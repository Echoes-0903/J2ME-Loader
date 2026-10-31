"""Check arm64 ELF LOAD alignment in the AAR and its resolved runtime AARs."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import zipfile


def verify(readelf, archives):
    count = 0
    with tempfile.TemporaryDirectory(prefix="j2me-native-check-") as temporary:
        library = Path(temporary) / "library.so"
        for archive in archives:
            with zipfile.ZipFile(archive) as source:
                for name in source.namelist():
                    if not name.endswith(".so") or not any(
                        abi in name for abi in ("/arm64-v8a/", "/android.arm64-v8a/")
                    ):
                        continue
                    # Do not extract archive paths: readelf only needs a single temporary file.
                    library.write_bytes(source.read(name))
                    info = subprocess.check_output([str(readelf), "-lW", str(library)], text=True)
                    loads = [line.split() for line in info.splitlines() if line.lstrip().startswith("LOAD ")]
                    if not loads or any(
                        int(fields[-1], 16) < 16384 or
                        (int(fields[2], 16) - int(fields[1], 16)) % 16384 != 0
                        for fields in loads
                    ):
                        raise ValueError(f"{archive.name}!{name}: not 16 KiB ELF aligned")
                    print(f"PASS {archive.name}!{name}")
                    count += 1
    if count == 0:
        raise ValueError("No arm64 shared libraries found")
    print(f"Verified {count} arm64 libraries across {len(archives)} AARs")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--readelf", type=Path, required=True)
    parser.add_argument("inputs", type=Path, nargs="+", help="AAR files or resolved runtime AAR directory")
    args = parser.parse_args()
    archives = []
    for item in args.inputs:
        if item.is_dir():
            files = sorted(item.glob("*.aar"))
            if not files:
                parser.error(f"No runtime AARs collected in {item}")
            archives.extend(files)
        else:
            archives.append(item)
    try:
        verify(args.readelf, archives)
    except (OSError, ValueError, subprocess.CalledProcessError, zipfile.BadZipFile) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
