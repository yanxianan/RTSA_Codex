#!/bin/sh
# 上板验证：重载驱动 → 跑 dma_benchmark → 汇总"完成数 / 中断 / 丢帧 / 写范围"
#
#   sh verify_dma.sh [module.ko] [秒数]
#   sh verify_dma.sh /home/root/rtsa_dma.ko 10
#
# 判据（build=2026-11-18c 及以后）：
#   - dmesg 出现 build=2026-11-18c
#   - write extent 里 unchanged ≈ 0
#   - driver: completed N 与 frames: N total 基本相等
#   - IRQ 增量与 completed 同量级
#   - rate 往 477 fps 靠

MOD=${1:-/home/root/rtsa_dma.ko}
DUR=${2:-10}
TOOL=${TOOL:-/home/root/dma_benchmark}

irq_count() {
    grep -i xilinx-dma-controller /proc/interrupts 2>/dev/null | awk '{print $2}'
}

pl_drops() {
    devmem 0xA0000138 32 2>/dev/null
}

echo "== reload driver =="
pkill -x dma_benchmark 2>/dev/null || true
sleep 1
rmmod rtsa_dma 2>/dev/null || true
insmod "$MOD" || { echo "insmod failed"; exit 1; }
sleep 1

echo "== build tag =="
dmesg | grep -i "rtsa_dma.*probed successfully" | tail -1

if [ ! -x "$TOOL" ]; then
    echo "tool not executable: $TOOL"
    exit 1
fi

I0=$(irq_count); D0=$(pl_drops)
echo
echo "== run ${DUR}s =="
"$TOOL" -t "$DUR"
RC=$?
I1=$(irq_count); D1=$(pl_drops)

echo
echo "== counters =="
echo "irq delta       : $((I1 - I0))"
echo "PL drops delta  : $((D1 - D0))"
echo "exit code       : $RC"
echo
echo "判读：unchanged 接近 0 且 driver completed ≈ frames total 才算通过；"
echo "      若 unchanged 仍占多数，用 insmod rtsa_dma.ko submit_slots=1 再跑一次。"
