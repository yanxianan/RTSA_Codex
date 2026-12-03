# 第 07 课　DMA 与内核驱动

> 本课读三个文件：
> `driver/DMA/rtsa_dma_uapi.h`（33 行）、`driver/DMA/rtsa_dma_driver.c`（495 行）、
> `src/sources/DmaSpectrumSource.cpp`（396 行）。
>
> 这是全项目最"底层"的一课，也是最能体现嵌入式功底的一课。
> 学完你要能回答：为什么必须写内核驱动？128 个托盘怎么转？
> 溢出时那个"自愈回填"到底解决了什么致命问题？

---

## 7.1 为什么不能让应用程序直接读 DMA

初学者常问：既然数据在内存里，为什么不能 `open("/dev/mem")` 直接读？

三个硬性原因：

1. **物理地址 vs 虚拟地址**：DMA 写的是物理地址，应用看到的是虚拟地址。
   中间隔着 MMU 页表，你不能假设两者相等。
2. **缓存一致性**：DMA 直接写内存，CPU 缓存里可能还是旧值。
   必须由驱动在合适的时机做 cache invalidate；应用自己做不到（也没有权限）。
3. **硬件寄存器**：启动 DMA、查询状态要写 AXI DMA 的寄存器。
   在 Linux 里裸操作外设寄存器会和其他驱动冲突，也可能被内核安全机制禁止。

所以标准做法是：

```
应用 → 字符设备 /dev/rtsa_dma → 驱动 → dmaengine 框架 → AXI DMA 硬件
```

**应用只负责"取帧、还帧"，不碰任何物理地址。**

---

## 7.2 硬件与设备树的连接点

设备树片段（`system-user.dtsi`）：

```dts
&amba_pl {
    rtsa_dma_node {
        compatible = "rtsa,spectrum-dma";
        dmas = <&axi_dma_0 0>;        /* 0 = S2MM（PL 到内存） */
        dma-names = "rx_chan";
        status = "okay";
    };
};

&axi_dma_0 { status = "okay"; };
```

三件事：

- `compatible` 是驱动匹配的钥匙：驱动的 `of_match_table` 写同样的字符串，
  内核 probe 时才会调用你的 `rtsa_dma_probe()`。
- `dmas = <&axi_dma_0 0>` 表示"我要用 axi_dma_0 的 0 号通道"（S2MM）。
  AXI DMA 有 MM2S（内存到 PL）和 S2MM（PL 到内存）两个方向，这里只用接收。
- 另外还预留了 128 MB CMA（`linux,cma`），保证 `dma_alloc_coherent` 能拿到
  32 MB 连续物理内存。**没有这块预留，32 MB 连续内存大概率分配失败。**

---

## 7.3 UAPI：应用和驱动之间的合同

```c
#define RTSA_RING_BUFFER_COUNT  128          // 128 个槽位
#define RTSA_BUFFER_SIZE        (256 * 1024) // 每槽 256 KiB

struct rtsa_buffer_info {
    __u32 index;          // 槽位号 0..127
    __u32 size;           // 实际有效字节数
    __u64 sequence;       // 驱动帧计数
    __u64 timestamp_ns;   // 完成时间戳
    __u32 status;         // 0=OK, 1=溢出/错误
    __u32 reserved;       // 显式填充，避免 64 位对齐问题
};

#define RTSA_IOC_START    _IO('R', 1)
#define RTSA_IOC_STOP     _IO('R', 2)
#define RTSA_IOC_DEQUEUE  _IOR('R', 3, struct rtsa_buffer_info)
#define RTSA_IOC_QUEUE    _IOW('R', 4, __u32)
```

### 为什么是 128 × 256 KiB

```
128 × 256 KiB = 32 MiB
```

- **256 KiB 一槽**：65,536 点 × 4 字节 = 256 KiB，刚好装下最大帧，不用改代码。
- **128 槽**：1,000 帧/秒时，128 槽 = **128 毫秒**的缓冲余量。

为什么需要这么深？因为 Linux 不是实时系统。
应用线程可能被调度走 10~50 毫秒（尤其在做磁盘 IO 或 GC 时）。
缓冲不够，DMA 就会因为没地方写而溢出丢帧。

### `reserved` 字段为什么必须存在

`struct` 里有 `__u32` 和 `__u64`，在 64 位 ARM 上编译器会自动插入 4 字节填充，
让 `timestamp_ns` 对齐到 8 字节。

如果不显式写 `reserved`：

```c
struct {
    __u32 index;      // 偏移 0
    __u32 size;       // 偏移 4
    __u64 sequence;   // 偏移 8（自动填充 4 字节）
    ...
}
```

内核栈上未初始化的填充字节，会被 `copy_to_user` 原样拷给应用——
这叫**内核信息泄漏**。显式写 `reserved` 并 `memset` 清零，是安全规范。

### 四个 ioctl 的语义

| 命令 | 方向 | 作用 |
|---|---|---|
| `START` | 应用→驱动 | 提交全部 128 个缓冲，开始接收 |
| `STOP` | 应用→驱动 | 停止、终止 DMA、唤醒等待者 |
| `DEQUEUE` | 驱动→应用 | 取一个"已完成"的槽位信息 |
| `QUEUE` | 应用→驱动 | 把一个用完的槽位还回去，重新提交 |

注意 `DEQUEUE` 之后槽位是 **FREE**，不是自动重新入队。
应用必须显式 `QUEUE`，否则这个槽位就永久退出了循环。
**这个设计把"数据什么时候用完"的决定权交给应用**——因为应用可能还在
`mmap` 出来的内存里读数据，驱动不能擅自覆盖。

---

## 7.4 probe：一次分配，切成 128 份

```c
static int rtsa_dma_probe(struct platform_device *pdev)
{
    dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(64));

    rtsa->rx_chan = dma_request_chan(&pdev->dev, "rx_chan");

    rtsa->dma_total_size = RTSA_RING_BUFFER_COUNT * RTSA_BUFFER_SIZE;   // 32 MiB
    rtsa->dma_base_vaddr = dma_alloc_coherent(&pdev->dev,
                                              rtsa->dma_total_size,
                                              &rtsa->dma_base_paddr,
                                              GFP_KERNEL);

    for (i = 0; i < RTSA_RING_BUFFER_COUNT; i++) {
        rtsa->slots[i].vaddr = rtsa->dma_base_vaddr + i * RTSA_BUFFER_SIZE;
        rtsa->slots[i].paddr = rtsa->dma_base_paddr + i * RTSA_BUFFER_SIZE;
        rtsa->slots[i].state = SLOT_STATE_FREE;
    }

    /* 注册字符设备、class、device 节点 */
}
```

### 为什么"一次大分配"而不是 128 次小分配

1. **连续性**：一次 `dma_alloc_coherent(32MB)` 拿到的是一整块物理连续内存，
   切成 128 份后每份都天然对齐到 256 KiB。
2. **失败率**：128 次分配，只要有一次失败就要回滚 127 次；
   一次分配要么成功要么失败，逻辑简单。
3. **mmap 简单**：应用一次 `mmap` 32 MB，用 `index * BUFFER_SIZE` 就能定位任意槽位。

`dma_alloc_coherent` 的含义是"这块内存的缓存一致性由架构保证"（通常是
uncacheable 或硬件维护一致性），所以 CPU 和 DMA 读写同一个地址时不需要手动
`cache flush/invalidate`。代价是 CPU 访问会慢一些，但这里 CPU 只读一次。

### 错误回滚

代码里用 `goto` 链：

```c
err_class_destroy: class_destroy(...);
err_cdev_del:      cdev_del(...);
err_unregister_region: unregister_chrdev_region(...);
err_free_dma:      dma_free_coherent(...);
err_free_chan:     dma_release_channel(...);
```

Linux 驱动的标准写法。每失败一步就跳到对应标签，把之前申请的资源按逆序释放。
**不能用 `return -ENOMEM` 直接返回**，否则前面申请的内存/设备号就泄漏了。

---

## 7.5 提交一个接收描述符

```c
static int rtsa_submit_rx_slot(struct rtsa_dma_dev *rtsa, __u32 slot_idx)
{
    struct dma_slot *slot = &rtsa->slots[slot_idx];

    struct dma_async_tx_descriptor *desc = dmaengine_prep_slave_single(
        rtsa->rx_chan,
        slot->paddr,                    // 目标物理地址
        RTSA_BUFFER_SIZE,               // 传输长度 256 KiB
        DMA_DEV_TO_MEM,                 // 方向：设备 → 内存（S2MM）
        DMA_PREP_INTERRUPT | DMA_CTRL_ACK);

    if (!desc) return -ENOMEM;

    desc->callback = rtsa_dma_rx_callback;
    desc->callback_param = slot;        // 回调时能找回是哪个槽

    slot->state = SLOT_STATE_QUEUED;
    slot->cookie = dmaengine_submit(desc);
    if (dma_submit_error(slot->cookie)) { ... }

    dma_async_issue_pending(rtsa->rx_chan);   // 通知 DMA 引擎"可以开始了"
    return 0;
}
```

三个关键点：

1. **`DMA_DEV_TO_MEM`**：方向必须是"设备到内存"，写反了数据流会错。
2. **`callback_param = slot`**：中断回调只有一个 `void*` 参数，
   必须靠它把"哪个槽完成了"传回去。这是 C 语言回调的常见写法。
3. **`issue_pending`**：`dmaengine_submit` 只是把描述符放进队列，
   必须再调 `issue_pending` 才是真正"踢一脚"让硬件开始搬。

**为什么 START 时一次性提交 128 个？**
DMA 引擎内部有一个描述符链，硬件完成一个自动取下一个。
一次提交 128 个，就能连续接收 128 帧而不需要 CPU 干预。
如果只提交 1 个，每帧都要中断里再提交，1,000 FPS 下就是 1,000 次中断处理，
CPU 会被打断到无法工作。

---

## 7.6 完成回调：全项目最巧的 20 行

```c
static void rtsa_dma_rx_callback(void *param)
{
    struct dma_slot *slot = param;
    struct rtsa_dma_dev *rtsa = slot->rtsa;

    size_t actual_size = RTSA_BUFFER_SIZE;
    struct dma_tx_state state;
    if (dmaengine_tx_status(rtsa->rx_chan, slot->cookie, &state) != DMA_ERROR
        && state.residue <= RTSA_BUFFER_SIZE) {
        actual_size = RTSA_BUFFER_SIZE - state.residue;   // 短包时得到真实长度
    }

    spin_lock_irqsave(&rtsa->lock, flags);
    if (!rtsa->is_running) { slot->state = FREE; unlock; return; }

    slot->info.sequence = ++rtsa->frame_seq;
    slot->info.timestamp_ns = ktime_get_ns();
    slot->info.size = actual_size;
    slot->state = SLOT_STATE_COMPLETED;

    next_head = (rtsa->completed_head + 1) % RTSA_RING_BUFFER_COUNT;
    if (next_head == rtsa->completed_tail) {
        /* 完成队列满了：应用没来得及取 */
        slot->info.status = 1;
        slot->state = SLOT_STATE_FREE;      // ① 关键：把槽位还给自己
        spin_unlock_irqrestore(&rtsa->lock, flags);
        rtsa_submit_rx_slot(rtsa, slot->index);   // ② 关键：立刻重新提交
        return;
    }

    slot->info.status = 0;
    rtsa->completed_queue[rtsa->completed_head] = slot->index;
    rtsa->completed_head = next_head;

    spin_unlock_irqrestore(&rtsa->lock, flags);
    wake_up_interruptible(&rtsa->rx_wait);
}
```

### 致命问题：如果溢出时只"记日志"会发生什么

假设按最朴素的写法：

```c
if (队列满) {
    dev_warn("overflow");
    return;                 // 只记录，什么都不做
}
```

那么：

1. 这次完成的槽位**既没有进完成队列，也没有重新提交给 DMA**；
2. 它变成"游离"状态，硬件和软件都不再管它；
3. 连续溢出 128 次后，**所有 128 个槽位都游离了**；
4. DMA 引擎没有可用的目标缓冲，**彻底停摆**，之后一帧都收不到；
5. 只能 `rmmod` + `insmod` 或重启系统。

这就是"128 次溢出后永久卡死"的经典 bug。

### 自愈回填怎么解决

```c
slot->state = SLOT_STATE_FREE;
spin_unlock_irqrestore(&rtsa->lock, flags);
rtsa_submit_rx_slot(rtsa, slot->index);
```

- 把槽位标记为空闲；
- **立刻**重新提交给 DMA 引擎，让它继续接收下一帧；
- 数据丢了（应用没看到），但**硬件环永远不枯竭**。

为什么必须在锁外调用 `rtsa_submit_rx_slot`？
因为它内部会调 `dmaengine_prep_slave_single` 和 `dmaengine_submit`，
这些函数可能会睡眠或获取其他锁。在自旋锁里做这些事会死锁或触发
"scheduling while atomic" 告警。

所以代码的顺序是：**锁内改状态 → 解锁 → 锁外重新提交**。
这是一个非常典型的"临界区最小化"示范。

> 需要客观说明的一点：这段代码在中断上下文（tasklet）里提交描述符，
> 多数 dmaengine 驱动允许，但部分驱动要求在线程化上下文提交。
> 上板长时间压测时值得复核，必要时改用 `tasklet_schedule` 或工作队列。

---

## 7.7 DEQUEUE / QUEUE 的细节

```c
case RTSA_IOC_DEQUEUE: {
    memset(&info, 0, sizeof(info));         // 清空填充字节
    spin_lock_irqsave(&rtsa->lock, flags);
    if (head == tail) { unlock; return -EAGAIN; }   // 没数据

    slot_idx = completed_queue[tail];
    tail = (tail + 1) % RING;

    info = slots[slot_idx].info;
    info.index = slot_idx;
    slots[slot_idx].state = SLOT_STATE_FREE;   // 交给应用，但未重新入队
    spin_unlock_irqrestore(&rtsa->lock, flags);

    if (copy_to_user(arg, &info, sizeof(info))) return -EFAULT;
}
```

`-EAGAIN` 是"现在没有，等会儿再来"的标准错误码。
应用侧的 `poll()` 会先阻塞等待，被唤醒后再 `DEQUEUE`。

```c
case RTSA_IOC_QUEUE: {
    copy_from_user(&slot_idx, arg, sizeof(slot_idx));
    if (slot_idx >= RING) return -EINVAL;

    spin_lock_irqsave(&rtsa->lock, flags);
    if (!is_running) { unlock; return -ENODEV; }

    if (slots[slot_idx].state == SLOT_STATE_QUEUED) {
        unlock;
        return -EBUSY;              // 防重复入队
    }
    slots[slot_idx].state = SLOT_STATE_QUEUED;   // 锁内预置状态
    spin_unlock_irqrestore(&rtsa->lock, flags);

    ret = rtsa_submit_rx_slot(rtsa, slot_idx);
    if (ret) { 锁内改回 FREE; }
}
```

两个防并发技巧：

1. **锁内预置 QUEUED**：如果先解锁再提交，两个线程同时 QUEUE 同一个槽，
   会提交两次描述符，DMA 写同一块内存两次，数据错乱。
   先占位再提交，第二个线程会看到 `-EBUSY`。
2. **失败回滚**：提交失败要把状态改回 FREE，否则这个槽永远卡在 QUEUED。

### poll 与 release

```c
static __poll_t rtsa_dma_poll(...)
{
    poll_wait(filp, &rtsa->rx_wait, wait);
    spin_lock_irqsave(&rtsa->lock, flags);
    if (!rtsa->is_running) mask |= EPOLLHUP | EPOLLERR;
    else if (head != tail)  mask |= EPOLLIN | EPOLLRDNORM;
    spin_unlock_irqrestore(&rtsa->lock, flags);
    return mask;
}
```

应用用 `poll(fd, 100ms)` 等待。100 ms 超时有两个作用：
没数据时不会永久阻塞；有数据时立刻返回。

```c
static int rtsa_dma_release(...)
{
    is_running = false;
    for (i...) slots[i].state = FREE;
    dmaengine_terminate_sync(rx_chan);
    wake_up_interruptible_all(&rx_wait);
    clear_bit(0, &is_opened);
}
```

**进程崩溃时内核会自动调 release**，所以 DMA 不会因为应用死掉而一直跑。
这是驱动必须做的"兜底清理"。

---

## 7.8 mmap：把 32 MB 映射给应用

```c
static int rtsa_dma_mmap(struct file *filp, struct vm_area_struct *vma)
{
    if (vma->vm_pgoff != 0) return -EINVAL;          // 只允许从 0 开始
    if (map_size > dma_total_size) return -EINVAL;

    return dma_mmap_coherent(&rtsa->pdev->dev, vma,
                             rtsa->dma_base_vaddr,
                             rtsa->dma_base_paddr,
                             map_size);
}
```

应用侧：

```cpp
void* mapBase = ::mmap(nullptr, totalMapSize, PROT_READ, MAP_SHARED, fd, 0);
// 第 index 个槽的地址：
const auto* raw = static_cast<const char*>(mapBase) + index * RTSA_BUFFER_SIZE;
```

`PROT_READ` 就够了——**应用只读，不写**。
`MAP_SHARED` 保证看到的是驱动那块内存，不是副本。

为什么不给 `PROT_WRITE`？因为应用写 DMA 缓冲会破坏下一帧数据，
而且没有意义。**最小权限原则。**

---

## 7.9 应用侧接收循环：四个设计决定

```cpp
while (!stopRequested_) {
    pollfd pfd = { fd, POLLIN, 0 };
    poll(&pfd, 1, 100);              // ① 100ms 超时，保证能响应 stop

    int batchCount = 0;
    while (!stop && batchCount < 64 && ioctl(fd, DEQUEUE, &info) == 0) {
        // ② 最多一次排空 64 帧
        producedFrames_++;
        if (info.status != 0) droppedFrames_++;

        // ③ 只有到 UI 刷新时刻，才复制数据
        if (elapsed >= refreshInterval && !hasFrameToPublish) {
            memcpy(tempRawBuffer.data(), rawData, binCount * 4);
            publishInfo = info;
            hasFrameToPublish = true;
        }

        // ④ 无论是否用这帧，立刻归还槽位
        ioctl(fd, RTSA_IOC_QUEUE, &info.index);
    }

    if (batchCount >= 64 && !hasFrameToPublish) std::this_thread::yield();

    if (hasFrameToPublish) { 转换 + 发布 }
}
```

### ① 为什么 poll 超时 100 ms

如果传 -1（永久阻塞），`stop()` 时线程卡在 poll 里出不来，
`join()` 会挂死。100 ms 超时保证最坏 100 ms 内能检查一次 `stopRequested_`。

### ② 为什么限制 64 帧

PL 可能一秒灌 6.4 万~27 万帧（`innovations/02` 记录的量级）。
如果 `while(DEQUEUE)` 不设上限，应用会永远在这个循环里出不来，
CPU 100%，GUI 线程被饿死，界面完全不响应。

限制 64 帧后，每批次结束都会回到外层循环：
检查 stop、可能 yield、可能发布 UI 帧。**保证公平调度。**

### ③ 为什么"只在需要时复制"

1,000 FPS 下，每秒有 1,000 次 `DEQUEUE`，但 UI 只需要 60 帧。
如果每帧都 `memcpy` 4 KiB，就是 4 MB/s 的无用拷贝。

所以先看时间：`elapsed >= 1/60` 才复制。
其余帧只归还槽位，数据直接丢弃——**这就是"丢帧"在 DMA 侧的实现**。

### ④ 为什么先归还再转换

顺序非常关键：

```cpp
memcpy(tempRawBuffer, rawData, ...);   // 先把数据拷出来
ioctl(QUEUE, &info.index);             // 立刻归还槽位
// 之后才做 log10 转换和发布
```

如果先做 `log10`（1,024 次）再归还，槽位被占用几毫秒，
128 个槽位在高帧率下很快就耗尽，DMA 开始丢帧。

**先把硬件资源还回去，再慢慢算。** 这是所有高吞吐驱动的通用原则。

---

## 7.10 int32 → dBFS：唯一的单位换算

```cpp
const float fullScale = 2147483648.0f;   // 2^31
for (std::size_t i = 0; i < binCount; ++i) {
    const std::size_t srcIdx = fftShift ? ((i + half) % binCount) : i;
    const int32_t rawVal = tempRawBuffer[srcIdx];
    const float mag = std::abs(static_cast<float>(rawVal));
    frame->bins[i] = (mag > 1.0f)
        ? (20.0f * std::log10(mag / fullScale))
        : -140.0f;
}
```

### FFT Shift

FFT 的自然输出顺序是 `[0, +f, ..., -f]`（DC 在第一个点）。
人看频谱习惯 DC 在中间，所以要"循环左移一半"：

```
原始：[DC, f1, f2, ..., fN/2-1, -fN/2, ..., -f1]
移后：[-fN/2, ..., -f1, DC, f1, ..., fN/2-1]
```

`(i + half) % binCount` 就是循环移位：读第 `i` 个输出时，
取原始数组的第 `i + half` 个（越界回绕）。

`enableFftShift` 默认 false，因为要不要移取决于 PL 是否已经做过 Shift。
**这是一个必须和 PL 对齐的配置项，不能猜。**

### 为什么小于 1 直接给 -140

`log10(0)` 是负无穷，`log10(1/2^31) = -186.6 dB`，都超出显示范围。
统一压到 -140，既避免非法值，又和默认纵轴底部一致。

### 这里缺了什么

对照第 01 课讲的协议，这段代码**默认载荷是裸 int32 数组**：

- 没有 magic / 版本校验；
- 没有 `binCount` 字段（直接用配置里的值）；
- 没有 `centerFrequencyHz/spanHz`（用 UI 配置值）；
- 没有 CRC；
- 没有序号（用的是驱动计数器 `info.sequence`）。

如果 PL 将来在载荷前加 64 字节帧头，这段代码必须同步修改，
否则会把帧头当成频点数据，整个频谱错位。

**这是当前实现与《PL/PS 协议确认清单》之间最大的差距**，
也是第 07 课最该记住的一句话：**代码假设了协议，但协议还没签。**

---

## 7.11 一帧的完整时序

```
PL AXI-Stream            内核驱动                     应用线程
     │                       │                            │
     │  ── 256KB 数据 ──▶    │                            │
     │                       │ 中断回调                    │
     │                       │  ├ 记录 seq/时间戳           │
     │                       │  ├ 完成队列满？──是─▶ 自愈回填
     │                       │  └ 入队 + wake_up           │
     │                       │                            │ poll 返回
     │                       │  ◀── DEQUEUE ──────────────┤
     │                       │  ──── info{index,seq} ────▶ │
     │                       │                            │ 读 mmap[index]
     │                       │                            │ memcpy 到临时缓冲
     │                       │  ◀── QUEUE(index) ─────────┤
     │                       │  ── 重新 prep+submit ──▶   │
     │  ◀── 下一个描述符 ──── │                            │
     │                       │                            │ 20log10 转换
     │                       │                            │ sink → 管线 → 屏幕
```

注意两条并行线：
**硬件流水线（左边）和应用处理（右边）是解耦的**，
中间靠 128 个槽位的环形缓冲做缓冲。这就是"削峰填谷"。

---

## 7.12 三个值得记下的观察（不是 bug，是风险）

1. **中断上下文提交描述符**：`rtsa_dma_rx_callback` 里直接
   `dmaengine_prep_slave_single` + `issue_pending`。
   多数驱动允许，但个别驱动要求在进程上下文提交。上板压测需复核。
2. **`info.size` 可能不准**：`dmaengine_tx_status` 的 `residue`
   在某些驱动上不更新，导致 `actual_size` 恒为 256 KiB。
   应用目前不依赖 `size`（固定读 `binCount × 4`），所以没出问题，
   但将来做变长帧会踩坑。
3. **DMA 源的 FFT 点数不跟 UI 走**：`MainWindow::configureSourceFromUi()`
   对 DMA 源只同步 `centerFrequencyHz` 和 `spanHz`，没有同步 `binCount`。
   所以界面上改 FFT 点数对 DMA 源无效，仍是 `DmaSourceConfig` 的默认 1,024。
   接真实 PL 时必须补上，并且要让 PL 一起改（这就是"控制面 epoch"的必要性）。

---

## 7.13 自测六题

1. 为什么应用不能直接用 `/dev/mem` 读 DMA 内存？说出两个原因。
2. 128 个槽位、每个 256 KiB，总共多少内存？1,000 FPS 下能缓冲多少毫秒？
3. 完成队列满时，如果只记日志不重新提交，会发生什么？
4. 为什么"自愈回填"必须放在自旋锁外面？
5. 应用为什么先 `QUEUE` 归还槽位，再做 `log10` 转换？
6. `(i + half) % binCount` 这行在做什么？

### 答案

1. 物理地址与虚拟地址不同（需 MMU 映射）；缓存一致性需驱动维护；
   另外裸操作外设寄存器会与其他驱动冲突。任答两点即可。
2. `128 × 256 KiB = 32 MiB`；`128 / 1,000 = 0.128 秒 = 128 毫秒`。
3. 该槽位既不在完成队列也不在 DMA 队列，成为游离状态；128 次后硬件无缓冲可用，DMA 永久停摆。
4. `dmaengine_prep_slave_single/submit` 可能睡眠或获取其他锁，
   在自旋锁临界区内调用会死锁或触发 "scheduling while atomic"。
5. 槽位是硬件资源，占用时间越长越容易耗尽；先归还再计算可让 DMA 继续写。
6. 循环移位，把 FFT 的零频（DC）从数组开头搬到中间，符合人看频谱的习惯。

---

## 7.14 面试三句话

> 驱动用 dmaengine 的 S2MM 通道，一次性申请 32 MiB coherent 内存切成 128 个 256 KiB 槽位，
> 应用通过 mmap 只读访问，用 DEQUEUE/QUEUE 两个 ioctl 完成"取帧-归还"的所有权交接。
> 完成队列满时如果只记日志，槽位会永久游离，128 次后 DMA 彻底停摆；
> 所以我做了自愈回填：标记空闲后立即重新提交描述符，锁内改状态、锁外提交，避免原子上下文死锁。
> 应用侧限制单次最多排空 64 帧、先归还槽位再转 dBFS，保证高帧率下 GUI 不被饿死。

---

下一课：**第 08 课　板端 60 FPS 的四次优化**。
会讲清 1,500 条垂线为什么是灾难、离屏渲染怎么把主线程从 37 ms 降到 2 ms、
RGB16 为什么能省掉 27 ms、瀑布图怎么做到零搬运滚屏。
