#!/usr/bin/env bash
# JLCPCB fabrication script for KiCad PCB projects
# Usage: ./gen-fab.sh [mode] [schematic_file]
#   mode: pcb    - Generate Gerber and drill files only (PCB fabrication)
#   mode: assembly - Generate Gerber, drill, position file, and BOM (full assembly)
#
# Requirements:
#   - kikit (install: pip install kikit)
#   - KiCad project files (.kicad_pcb, .kicad_sch)

set -euo pipefail

# Configuration
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Find KiCad project files
PCB_FILE="$(find "$SCRIPT_DIR" -maxdepth 1 -name "*.kicad_pcb" -type f | head -n1)"
PROJ_NAME="$(basename "${PCB_FILE%.kicad_pcb}")"

# Default output directory
OUTPUT_DIR="${SCRIPT_DIR}/jlcpcb-fabrication"

usage() {
    cat <<EOF
Usage: $(basename "$0") [mode] [schematic_file]

Modes:
  pcb        - Generate Gerber and drill files only (PCB fabrication)
  assembly   - Generate Gerber, drill, position file, and BOM (full assembly)

Arguments:
  schematic_file  Path to .kicad_sch file (required for assembly mode)

Examples:
  $(basename "$0") pcb
  $(basename "$0") assembly ESP32-Liligo-Disp-Temp-Hat.kicad_sch

EOF
    exit 1
}

# Check arguments
MODE="${1:-pcb}"
case "$MODE" in
    pcb|assembly) ;;
    *) usage ;;
esac

if [[ "$MODE" == "assembly" ]]; then
    SCHEMATIC_FILE="${2:-}"
    if [[ -z "$SCHEMATIC_FILE" ]]; then
        echo "Error: Schematic file required for assembly mode"
        usage
    fi
    if [[ ! -f "$SCHEMATIC_FILE" ]]; then
        echo "Error: Schematic file not found: $SCHEMATIC_FILE"
        exit 1
    fi
fi

# Check for kikit
if ! command -v kikit &> /dev/null; then
    echo "Error: kikit not found. Install with: pip install kikit"
    exit 1
fi

# Check for KiCad PCB file
if [[ -z "$PCB_FILE" ]]; then
    echo "Error: No .kicad_pcb file found in $SCRIPT_DIR"
    exit 1
fi

echo "============================================"
echo "JLCPCB Fabrication Script"
echo "============================================"
echo "Project: $PROJ_NAME"
echo "Source: $PCB_FILE"
echo "Mode: $MODE"
echo "Output: $OUTPUT_DIR"
echo ""

# Create output directory
mkdir -p "$OUTPUT_DIR"

if [[ "$MODE" == "pcb" ]]; then
    echo "Generating PCB fabrication files (Gerber + Drill)..."

    # Use kikit's jlcpcb fab mode without assembly
    kikit fab jlcpcb \
        --no-assembly \
        --autoname \
        --drc \
        "$PCB_FILE" \
        "$OUTPUT_DIR"

    echo ""
    echo "Done! Files generated in: $OUTPUT_DIR"
else
    echo "Generating full assembly files (Gerber + Drill + Position + BOM)..."

    # Use kikit's jlcpcb fab mode with assembly
    kikit fab jlcpcb \
        --assembly \
        --schematic "$SCHEMATIC_FILE" \
        --autoname \
        --drc \
        "$PCB_FILE" \
        "$OUTPUT_DIR"

    echo ""
    echo "Done! Files generated in: $OUTPUT_DIR"
fi

echo ""
echo "Archive created: $OUTPUT_DIR/${PROJ_NAME}_jlcpcb.zip"
echo "Upload to: https://jlcpcb.com/"
