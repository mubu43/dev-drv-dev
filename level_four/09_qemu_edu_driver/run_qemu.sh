#!/bin/bash
# run_qemu.sh - Launch a QEMU VM with the edu PCI device
#
# This script downloads a tiny Linux image (if needed) and boots QEMU
# with the -device edu flag so you can test the edu PCI driver.
#
# Prerequisites:
#   - QEMU installed: sudo apt install qemu-system-x86
#   - A bootable Linux image (script provides instructions)
#
# Usage:
#   ./run_qemu.sh              # Launch with default settings
#   ./run_qemu.sh /path/to.img # Launch with custom disk image

set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
QEMU_CMD="qemu-system-x86_64"

# Check QEMU is installed
if ! command -v "$QEMU_CMD" &>/dev/null; then
    echo "ERROR: $QEMU_CMD not found."
    echo "Install with: sudo apt install qemu-system-x86"
    exit 1
fi

# Default: Use current kernel and initrd if available (for quick VM boot)
KERNEL="/boot/vmlinuz-$(uname -r)"
INITRD="/boot/initrd.img-$(uname -r)"
DISK_IMAGE="${1:-}"

echo "=========================================="
echo "  QEMU edu Device Test Environment"
echo "=========================================="
echo ""

# ---- Option A: Boot from disk image ----
if [[ -n "$DISK_IMAGE" ]]; then
    if [[ ! -f "$DISK_IMAGE" ]]; then
        echo "ERROR: Disk image not found: $DISK_IMAGE"
        exit 1
    fi
    echo "Booting from disk image: $DISK_IMAGE"
    echo ""
    $QEMU_CMD \
        -m 512 \
        -enable-kvm \
        -drive file="$DISK_IMAGE",format=qcow2 \
        -device edu \
        -serial mon:stdio \
        -nographic
    exit 0
fi

# ---- Option B: Direct kernel boot (fastest for testing) ----
if [[ -f "$KERNEL" && -f "$INITRD" ]]; then
    echo "Direct kernel boot using host kernel"
    echo "  Kernel: $KERNEL"
    echo "  Initrd: $INITRD"
    echo ""
    echo "NOTE: The VM will boot to an initramfs shell."
    echo "      Copy the edu_driver.ko and test_edu into the initrd"
    echo "      or use a full disk image (see Option C below)."
    echo ""
    echo "Press Ctrl+A then X to exit QEMU."
    echo ""

    $QEMU_CMD \
        -m 512 \
        -enable-kvm \
        -kernel "$KERNEL" \
        -initrd "$INITRD" \
        -append "console=ttyS0 root=/dev/ram0" \
        -device edu \
        -serial mon:stdio \
        -nographic
    exit 0
fi

# ---- Option C: Instructions for creating a test VM ----
echo "No bootable image found. Here's how to set up a test VM:"
echo ""
echo "=== Quick Method: Use your current system ==="
echo ""
echo "If you're ALREADY running in a VM or a test machine, you can"
echo "test the edu driver directly on this system (nested VM):"
echo ""
echo "  # Start QEMU from THIS directory with edu device:"
echo "  $QEMU_CMD -m 1G -enable-kvm -hda /path/to/disk.qcow2 -device edu -nographic -serial mon:stdio"
echo ""
echo "=== Full Method: Create a Debian Test VM ==="
echo ""
echo "  # 1. Create a disk image"
echo "  qemu-img create -f qcow2 edu_test.qcow2 8G"
echo ""
echo "  # 2. Install Debian (download netinst ISO from debian.org)"
echo "  $QEMU_CMD -m 1G -enable-kvm \\"
echo "      -hda edu_test.qcow2 \\"
echo "      -cdrom debian-12-amd64-netinst.iso \\"
echo "      -boot d -nographic -serial mon:stdio"
echo ""
echo "  # 3. After install, boot with edu device:"
echo "  $QEMU_CMD -m 1G -enable-kvm \\"
echo "      -hda edu_test.qcow2 \\"
echo "      -device edu \\"
echo "      -nographic -serial mon:stdio"
echo ""
echo "  # 4. Inside the VM, verify edu device appeared:"
echo "  lspci -d 1234:11e8 -v"
echo ""
echo "  # 5. Copy, build, and test the driver:"
echo "  # (Use scp/shared folder/virtio-9p to transfer files)"
echo "  make"
echo "  sudo insmod edu_driver.ko"
echo "  sudo ./test_edu"
echo ""
echo "=== Minimal Method: Use Alpine Linux ==="
echo ""
echo "  # Download Alpine virtual ISO (~60MB):"
echo "  wget https://dl-cdn.alpinelinux.org/alpine/v3.19/releases/x86_64/alpine-virt-3.19.0-x86_64.iso"
echo ""
echo "  # Create disk and install:"
echo "  qemu-img create -f qcow2 alpine.qcow2 2G"
echo "  $QEMU_CMD -m 512 -enable-kvm \\"
echo "      -hda alpine.qcow2 \\"
echo "      -cdrom alpine-virt-3.19.0-x86_64.iso \\"
echo "      -boot d -nographic -serial mon:stdio"
echo ""
echo "  # Inside Alpine: setup-alpine, then reboot with -device edu"
echo "  # Install kernel headers: apk add linux-virt-dev gcc make"
echo ""
