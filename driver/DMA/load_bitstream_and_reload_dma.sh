#!/bin/sh
# Load a full PL bitstream and re-probe the RTSA DMA driver.
#
# Why this is required:
#   The ZynqMP boot image may configure the PL after Linux has already probed
#   the AXI DMA driver. Reconfiguring the PL clears AXI DMA DMACR, including
#   the IOC/DLY/ERR interrupt enables. The dmaengine driver does not restore
#   those bits on RTSA_IOC_START, so a first frame can complete with IOC=1 but
#   no CPU interrupt, and the descriptor ring stops after one transfer.
#
# Usage:
#   sh load_bitstream_and_reload_dma.sh [bitstream]
#
set -eu

BITSTREAM="${1:-/home/root/DMA_TOP_20261117.bit}"
MODULE="${RTSA_DMA_MODULE:-/home/root/rtsa_dma.ko}"

if [ ! -f "$BITSTREAM" ]; then
    echo "bitstream not found: $BITSTREAM" >&2
    exit 1
fi

if [ ! -f "$MODULE" ]; then
    echo "driver module not found: $MODULE" >&2
    exit 1
fi

echo "[1/3] stopping userspace and unloading the driver"
# Unload before reconfiguring the PL: a reconfiguration while descriptors are
# still queued can complete against a design that no longer exists.
pkill rtsa_app 2>/dev/null || true
sleep 1
rmmod rtsa_dma 2>/dev/null || true
if lsmod 2>/dev/null | grep -q '^rtsa_dma'; then
    echo "rmmod rtsa_dma failed: device still open?" >&2
    exit 1
fi

echo "[2/3] loading bitstream: $BITSTREAM"
fpgautil -b "$BITSTREAM" -f Full -n full

echo "[3/3] loading driver and checking DMA interrupt enables"
insmod "$MODULE"

DMACR="$(devmem 0xA0080030 32 2>/dev/null || true)"
echo "S2MM_DMACR=$DMACR"
if [ -n "$DMACR" ]; then
    if [ $((DMACR & 0x7000)) -eq $((0x7000)) ]; then
        echo "IRQ enable bits present (IOC/DLY/ERR)"
    else
        echo "warning: expected IOC/DLY/ERR bits (0x7000) in DMACR" >&2
    fi
fi

if [ -c /dev/rtsa_dma ]; then
    echo "/dev/rtsa_dma present"
else
    echo "warning: /dev/rtsa_dma missing; check dmesg for probe errors" >&2
fi
