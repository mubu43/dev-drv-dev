#!/bin/bash
# build_qemu.sh - Download QEMU source, patch in mydev, and build
#
# This script automates setting up a custom QEMU build with our
# "mydev" PCI device. It:
#   1. Clones the QEMU source (or uses existing checkout)
#   2. Copies pci_mydev.c into the source tree
#   3. Patches the build system (meson.build, Kconfig)
#   4. Builds QEMU
#
# Usage:
#   ./build_qemu.sh                    # Full build from scratch
#   ./build_qemu.sh --patch-only       # Just patch, don't build
#   ./build_qemu.sh --qemu-dir /path   # Use existing QEMU checkout
#
# Prerequisites:
#   sudo apt install git build-essential ninja-build pkg-config \
#       libglib2.0-dev libpixman-1-dev libslirp-dev python3-venv

set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
QEMU_VERSION="v9.1.0"
QEMU_DIR="${QEMU_DIR:-$SCRIPT_DIR/qemu}"
PATCH_ONLY=0

# Parse arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --patch-only)
            PATCH_ONLY=1
            shift
            ;;
        --qemu-dir)
            QEMU_DIR="$2"
            shift 2
            ;;
        -h|--help)
            echo "Usage: $0 [--patch-only] [--qemu-dir /path/to/qemu]"
            echo ""
            echo "Downloads QEMU source, patches in mydev device, and builds."
            echo ""
            echo "Options:"
            echo "  --patch-only     Only patch source, don't build"
            echo "  --qemu-dir PATH  Use existing QEMU source checkout"
            exit 0
            ;;
        *)
            echo "Unknown option: $1"
            exit 1
            ;;
    esac
done

echo "=========================================="
echo "  Building QEMU with mydev PCI Device"
echo "=========================================="
echo ""

# Step 1: Get QEMU source
if [[ ! -d "$QEMU_DIR" ]]; then
    echo "[1/4] Cloning QEMU $QEMU_VERSION (this may take a few minutes)..."
    git clone --depth 1 --branch "$QEMU_VERSION" \
        https://gitlab.com/qemu-project/qemu.git "$QEMU_DIR"
    echo "  Done."
else
    echo "[1/4] Using existing QEMU source at: $QEMU_DIR"
fi
echo ""

# Step 2: Copy device source
echo "[2/4] Copying pci_mydev.c into QEMU source tree..."
cp "$SCRIPT_DIR/qemu_device/pci_mydev.c" "$QEMU_DIR/hw/misc/pci_mydev.c"
echo "  Copied to: hw/misc/pci_mydev.c"
echo ""

# Step 3: Patch build system
echo "[3/4] Patching build system..."

# Patch meson.build
MESON_FILE="$QEMU_DIR/hw/misc/meson.build"
if ! grep -q "CONFIG_PCI_MYDEV" "$MESON_FILE" 2>/dev/null; then
    echo "" >> "$MESON_FILE"
    echo "system_ss.add(when: 'CONFIG_PCI_MYDEV', if_true: files('pci_mydev.c'))" >> "$MESON_FILE"
    echo "  Patched meson.build"
else
    echo "  meson.build already patched"
fi

# Patch Kconfig
KCONFIG_FILE="$QEMU_DIR/hw/misc/Kconfig"
if ! grep -q "PCI_MYDEV" "$KCONFIG_FILE" 2>/dev/null; then
    echo "" >> "$KCONFIG_FILE"
    echo "config PCI_MYDEV" >> "$KCONFIG_FILE"
    echo "    bool" >> "$KCONFIG_FILE"
    echo "    default y" >> "$KCONFIG_FILE"
    echo "    depends on PCI" >> "$KCONFIG_FILE"
    echo "  Patched Kconfig"
else
    echo "  Kconfig already patched"
fi

echo ""

if [[ $PATCH_ONLY -eq 1 ]]; then
    echo "Patch-only mode. Source is ready at: $QEMU_DIR"
    echo ""
    echo "To build manually:"
    echo "  cd $QEMU_DIR"
    echo "  mkdir -p build && cd build"
    echo "  ../configure --target-list=x86_64-softmmu --enable-kvm"
    echo "  make -j\$(nproc)"
    exit 0
fi

# Step 4: Build QEMU
echo "[4/4] Building QEMU (this will take several minutes)..."
cd "$QEMU_DIR"
mkdir -p build
cd build

# Configure for x86_64 only (faster build)
../configure --target-list=x86_64-softmmu --enable-kvm

# Build with all available cores
make -j"$(nproc)"

echo ""
echo "=========================================="
echo "  Build Complete!"
echo "=========================================="
echo ""
echo "QEMU binary: $QEMU_DIR/build/qemu-system-x86_64"
echo ""
echo "Test the device:"
echo "  $QEMU_DIR/build/qemu-system-x86_64 -device mydev -device help | grep mydev"
echo ""
echo "Run with your VM:"
echo "  $QEMU_DIR/build/qemu-system-x86_64 -m 1G -enable-kvm \\"
echo "      -hda your_vm.qcow2 \\"
echo "      -device mydev \\"
echo "      -nographic -serial mon:stdio"
echo ""
echo "Inside the VM:"
echo "  lspci -d 1234:beef -v"
