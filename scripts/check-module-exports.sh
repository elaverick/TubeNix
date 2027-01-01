#!/usr/bin/env bash
set -euo pipefail

NM=aarch64-linux-gnu-nm
VMLINUX=build/kernel/vmlinux
MODULE=build/artifacts/tubenux.ko
REPORT=build/artifacts/tubenux-symbol-check.txt

if (( $# > 0 )); then VMLINUX="$1"; fi
if (( $# > 1 )); then MODULE="$2"; fi
if (( $# > 2 )); then REPORT="$3"; fi

for required in "$VMLINUX" "$MODULE"; do
  if [[ ! -s "$required" ]]; then
    echo "Missing symbol-check input: $required" >&2
    exit 1
  fi
done
if ! command -v "$NM" >/dev/null 2>&1; then
  echo "Missing symbol inspection tool: $NM" >&2
  exit 1
fi

mkdir -p "$(dirname "$REPORT")"
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

# A modules_prepare-only kernel build does not create Module.symvers.
# CONFIG_MODVERSIONS is disabled, so CRC matching is not required; resolve
# module imports against the actual
# export tables linked into vmlinux instead of trusting modpost's warnings.
"$NM" -u "$MODULE" |
  awk '$1 == "U" { print $2 }' |
  LC_ALL=C sort -u > "$TMP_DIR/module-imports.txt"

"$NM" -a "$VMLINUX" |
  awk '
    {
      symbol = $NF
      if (symbol ~ /^__ksymtab_gpl_/) {
        sub(/^__ksymtab_gpl_/, "", symbol)
        print symbol
      } else if (symbol ~ /^__ksymtab_/) {
        sub(/^__ksymtab_/, "", symbol)
        print symbol
      }
    }
  ' |
  LC_ALL=C sort -u > "$TMP_DIR/kernel-exports.txt"

comm -23 "$TMP_DIR/module-imports.txt" "$TMP_DIR/kernel-exports.txt" \
  > "$TMP_DIR/unresolved.txt"

if [[ -s "$TMP_DIR/unresolved.txt" ]]; then
  echo "TubeNix module imports symbols that are not exported by vmlinux:" >&2
  cat "$TMP_DIR/unresolved.txt" >&2
  exit 1
fi

IMPORT_COUNT="$(wc -l < "$TMP_DIR/module-imports.txt" | tr -d ' ')"
EXPORT_COUNT="$(wc -l < "$TMP_DIR/kernel-exports.txt" | tr -d ' ')"
{
  echo "TubeNix external-module symbol validation"
  echo "Kernel image: $VMLINUX"
  echo "Module: $MODULE"
  echo "Imported symbols checked: $IMPORT_COUNT"
  echo "Kernel exports found: $EXPORT_COUNT"
  echo "Result: all module imports resolve to kernel __ksymtab exports."
  echo
  echo "Imported symbols:"
  cat "$TMP_DIR/module-imports.txt"
} > "$REPORT"

cat "$REPORT"
