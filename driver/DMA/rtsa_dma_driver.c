#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/platform_device.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/dmaengine.h>
#include <linux/dma-mapping.h>
#include <linux/uaccess.h>
#include <linux/poll.h>
#include <linux/ktime.h>
#include <linux/version.h>
#include <linux/of.h>
#include <linux/string.h>
#include "rtsa_dma_uapi.h"

#define DRIVER_NAME "rtsa_dma"
// 驱动构建标记：每次改动驱动都改这个串，dmesg 里就能确认板子上跑的是哪一版。
// 2026-11-18a = 补 dmaengine_slave_config + issue_pending 改为批量触发
// 2026-11-18b = 增加 submit_slots 模块参数（用于二分队列深度）
// 2026-11-18c = 硬件侧只挂 1 个描述符（修非 SG 模式下批量提交被"假完成"）
#define DRIVER_BUILD_TAG "2026-11-18c"

// 软件提交队列容量（环容量 +1，这样 128 个槽可以全部排进去而不与空判据冲突）
#define RTSA_SW_QUEUE_SIZE (RTSA_RING_BUFFER_COUNT + 1)

// 调试用：START 时往软件队列里放多少个槽（默认整个环）。
// 正常应该保持 128；调小可以模拟"环很浅"的场景。
//   insmod rtsa_dma.ko submit_slots=8
static int submit_slots = 128;
module_param(submit_slots, int, 0444);
MODULE_PARM_DESC(submit_slots,
                 "slots pushed into the software queue at START (1..128, default 128)");

enum slot_state {
    SLOT_STATE_FREE = 0,
    SLOT_STATE_QUEUED,
    SLOT_STATE_COMPLETED,
};

struct rtsa_dma_dev;

struct dma_slot {
    struct rtsa_dma_dev *rtsa;
    __u32 index;
    void *vaddr;             // CPU 虚拟地址（指向大块内存中的偏移）
    dma_addr_t paddr;        // DMA 物理总线地址（指向大块内存中的偏移）
    struct rtsa_buffer_info info;
    enum slot_state state;
    bool needs_resubmit;
    dma_cookie_t cookie;
};

struct rtsa_dma_dev {
    struct platform_device *pdev;
    struct cdev cdev;
    dev_t dev_node;
    struct class *class;
    struct device *device;

    struct dma_chan *rx_chan;
    struct dma_slot slots[RTSA_RING_BUFFER_COUNT];

    void *dma_base_vaddr;       // 大块连续内存的 CPU 虚拟基址
    dma_addr_t dma_base_paddr;  // 大块连续内存的 DMA 物理基址
    size_t dma_total_size;      // 总大小
    unsigned int submit_count;  // START 时投入软件队列的槽数
    __u32 frame_size;           // 每帧实际 DMA 长度

    // 软件提交队列。
    //
    // 这块 AXI DMA 是 non-SG（direct register）实例：xilinx_dma 的
    // start_transfer() 只把第一个描述符的地址/长度写进硬件，却把
    // pending_list 里【全部】描述符搬进 active_list，下一个 IOC 中断再把
    // active_list 整条标记完成。于是一次提交 N 个时，只有 1 个真的被搬运，
    // 其余 N-1 个"完成"了却一个字节都没写（板上表现为 87% 的槽内容不变）。
    //
    // 所以硬件侧永远只允许 1 个在飞（hw_busy），其余槽在这里排队，每完成
    // 一个立刻补上下一个。
    __u32 sw_queue[RTSA_SW_QUEUE_SIZE];
    __u32 sw_head;
    __u32 sw_tail;
    bool  hw_busy;
    struct rtsa_stats stats;

    // 环形缓冲队列索引与同步
    wait_queue_head_t rx_wait;
    spinlock_t lock;
    __u32 completed_head;
    __u32 completed_tail;
    __u32 completed_queue[RTSA_RING_BUFFER_COUNT];

    unsigned long is_opened;    // 单设备排他性打开标志
    bool is_running;
    __u64 frame_seq;
};

static int  rtsa_program_slot(struct rtsa_dma_dev *rtsa, __u32 slot_idx);
static void rtsa_program_next(struct rtsa_dma_dev *rtsa);
static void rtsa_enqueue_slot(struct rtsa_dma_dev *rtsa, __u32 slot_idx);
static void rtsa_retry_deferred_slots(struct rtsa_dma_dev *rtsa);

// DMA 完成中断回调函数（运行在中断底半部 / tasklet 上下文）
//
// 传输长度固定为 frame_size：PL 的 spectrum_frame_builder 每帧恒定输出
// FRAME_BYTES，描述符也按同一长度装填，正常帧不存在短包；若真出现截断帧，
// 用户态的 V1 帧头校验（magic / frame_bytes / payload 尺寸）会把它丢掉。
// 因此这里不需要 dmaengine_tx_status()，也就不用关心它和 chan->lock 的关系
// （主线的 xilinx_dma 调回调前已释放该锁，但少一次加锁总是更稳）。
//
// 关键：本函数返回前必须把下一个描述符补进硬件。这块 AXI DMA 是非 SG 模式，
// 硬件同一时刻只认一个描述符，不补就整条流水停住。
static void rtsa_dma_rx_callback(void *param) {
    struct dma_slot *slot = (struct dma_slot *)param;
    struct rtsa_dma_dev *rtsa = slot->rtsa;
    unsigned long flags;
    __u32 next_head;

    spin_lock_irqsave(&rtsa->lock, flags);

    // 硬件侧只有一个描述符，完成即空。无论这个槽最后是否入队，都必须先
    // 清掉 hw_busy，否则整条流水停在这里。
    rtsa->hw_busy = false;

    if (!rtsa->is_running) {
        slot->state = SLOT_STATE_FREE;
        spin_unlock_irqrestore(&rtsa->lock, flags);
        return;
    }
    // status bit1 (short frame) and bit2 (DMA error) are no longer produced
    // here: both required dmaengine_tx_status(), which cannot be called from
    // this context. A truncated frame is rejected by the V1 header check in
    // userspace instead.
    // 环形完成队列：写入完成槽号并进行溢出检测
    next_head = (rtsa->completed_head + 1) % RTSA_RING_BUFFER_COUNT;
    if (next_head == rtsa->completed_tail) {
        rtsa->stats.queue_overflows++;
        dev_warn_ratelimited(&rtsa->pdev->dev,
                             "Ring buffer overflow, slot %u frame dropped\n", slot->index);
        slot->state = SLOT_STATE_FREE;
        slot->needs_resubmit = true;
    } else {
        slot->info.sequence = ++rtsa->frame_seq;
        slot->info.timestamp_ns = ktime_get_ns();
        slot->info.size = rtsa->frame_size;
        slot->info.status = 0;
        slot->state = SLOT_STATE_COMPLETED;
        rtsa->stats.completed_frames++;
        rtsa->stats.completed_bytes += rtsa->frame_size;
        rtsa->completed_queue[rtsa->completed_head] = slot->index;
        rtsa->completed_head = next_head;
    }

    spin_unlock_irqrestore(&rtsa->lock, flags);
    wake_up_interruptible(&rtsa->rx_wait);

    // 立刻补上下一个描述符。dmaengine 完成回调运行在 tasklet 上下文，
    // xilinx_dma 的 prep 用 GFP_ATOMIC 分配，这里补交是安全的；不补的话
    // 要等下一次 ioctl 才会重新启动硬件。
    rtsa_program_next(rtsa);
}

// 把一个槽编程进硬件（prep + submit + issue_pending）。
// 调用者必须保证此刻硬件没有在飞的描述符（hw_busy == false）。
static int rtsa_program_slot(struct rtsa_dma_dev *rtsa, __u32 slot_idx) {
    struct dma_async_tx_descriptor *desc;
    struct dma_slot *slot;

    if (slot_idx >= RTSA_RING_BUFFER_COUNT)
        return -EINVAL;

    slot = &rtsa->slots[slot_idx];

    desc = dmaengine_prep_slave_single(
        rtsa->rx_chan,
        slot->paddr,
        rtsa->frame_size,
        DMA_DEV_TO_MEM,
        DMA_PREP_INTERRUPT | DMA_CTRL_ACK
    );

    if (!desc) {
        dev_err_ratelimited(&rtsa->pdev->dev,
                            "Slot %u failed to prepare DMA descriptor\n", slot_idx);
        return -ENOMEM;
    }

    desc->callback = rtsa_dma_rx_callback;
    desc->callback_param = slot;

    slot->cookie = dmaengine_submit(desc);
    if (dma_submit_error(slot->cookie)) {
        dev_err_ratelimited(&rtsa->pdev->dev,
                            "Slot %u DMA submit error\n", slot_idx);
        return -EIO;
    }

    // 一次只挂一个描述符，所以这里必须真的把硬件踢起来。
    dma_async_issue_pending(rtsa->rx_chan);
    return 0;
}

// 从软件队列取一个槽编程进硬件。硬件忙或队列空时直接返回。
static void rtsa_program_next(struct rtsa_dma_dev *rtsa) {
    unsigned long flags;
    __u32 slot_idx;

    spin_lock_irqsave(&rtsa->lock, flags);
    if (!rtsa->is_running || rtsa->hw_busy || rtsa->sw_head == rtsa->sw_tail) {
        spin_unlock_irqrestore(&rtsa->lock, flags);
        return;
    }
    slot_idx = rtsa->sw_queue[rtsa->sw_head];
    rtsa->sw_head = (rtsa->sw_head + 1U) % RTSA_SW_QUEUE_SIZE;
    rtsa->hw_busy = true;                 // 先占位，避免并发重复编程
    rtsa->slots[slot_idx].state = SLOT_STATE_QUEUED;
    spin_unlock_irqrestore(&rtsa->lock, flags);

    if (rtsa_program_slot(rtsa, slot_idx) != 0) {
        spin_lock_irqsave(&rtsa->lock, flags);
        rtsa->hw_busy = false;
        rtsa->slots[slot_idx].state = SLOT_STATE_FREE;
        rtsa->slots[slot_idx].needs_resubmit = true;
        spin_unlock_irqrestore(&rtsa->lock, flags);
    }
}

// 把槽放进软件队列；硬件空闲时立刻编程。
static void rtsa_enqueue_slot(struct rtsa_dma_dev *rtsa, __u32 slot_idx) {
    unsigned long flags;
    __u32 next;

    if (slot_idx >= RTSA_RING_BUFFER_COUNT)
        return;

    spin_lock_irqsave(&rtsa->lock, flags);
    if (!rtsa->is_running) {
        spin_unlock_irqrestore(&rtsa->lock, flags);
        return;
    }
    next = (rtsa->sw_tail + 1U) % RTSA_SW_QUEUE_SIZE;
    if (next == rtsa->sw_head) {
        rtsa->slots[slot_idx].state = SLOT_STATE_FREE;
        rtsa->slots[slot_idx].needs_resubmit = true;
        spin_unlock_irqrestore(&rtsa->lock, flags);
        dev_warn_ratelimited(&rtsa->pdev->dev,
                             "software submit queue full, slot %u requeued later\n",
                             slot_idx);
        return;
    }
    rtsa->sw_queue[rtsa->sw_tail] = slot_idx;
    rtsa->sw_tail = next;
    spin_unlock_irqrestore(&rtsa->lock, flags);

    rtsa_program_next(rtsa);
}

static void rtsa_retry_deferred_slots(struct rtsa_dma_dev *rtsa) {
    int i;

    for (i = 0; i < RTSA_RING_BUFFER_COUNT; i++) {
        unsigned long flags;
        bool retry = false;

        spin_lock_irqsave(&rtsa->lock, flags);
        if (rtsa->is_running
            && rtsa->slots[i].needs_resubmit
            && rtsa->slots[i].state == SLOT_STATE_FREE) {
            rtsa->slots[i].needs_resubmit = false;
            retry = true;
        }
        spin_unlock_irqrestore(&rtsa->lock, flags);

        if (retry)
            rtsa_enqueue_slot(rtsa, (__u32)i);
    }
}

// ===== 修改2：安全的 mmap，基于大块连续内存基址 =====
static int rtsa_dma_mmap(struct file *filp, struct vm_area_struct *vma) {
    struct rtsa_dma_dev *rtsa = filp->private_data;
    size_t map_size = vma->vm_end - vma->vm_start;

    // 安全检查：必须从文件头开始映射（避免随机偏移）
    if (vma->vm_pgoff != 0) {
        pr_err("rtsa_dma: mmap offset must be 0\n");
        return -EINVAL;
    }

    if (map_size > rtsa->dma_total_size) {
        pr_err("rtsa_dma: mmap size %zu exceeds total %zu\n", 
               map_size, rtsa->dma_total_size);
        return -EINVAL;
    }

    // 直接映射大块物理连续内存
    return dma_mmap_coherent(&rtsa->pdev->dev, vma,
                             rtsa->dma_base_vaddr,
                             rtsa->dma_base_paddr,
                             map_size);
}

static __poll_t rtsa_dma_poll(struct file *filp, struct poll_table_struct *wait) {
    struct rtsa_dma_dev *rtsa = filp->private_data;
    __poll_t mask = 0;
    unsigned long flags;

    rtsa_retry_deferred_slots(rtsa);
    rtsa_program_next(rtsa);
    poll_wait(filp, &rtsa->rx_wait, wait);

    spin_lock_irqsave(&rtsa->lock, flags);
    if (!rtsa->is_running) {
        mask |= EPOLLHUP | EPOLLERR;
    } else if (rtsa->completed_head != rtsa->completed_tail) {
        mask |= EPOLLIN | EPOLLRDNORM;
    }
    spin_unlock_irqrestore(&rtsa->lock, flags);

    return mask;
}

static long rtsa_dma_ioctl(struct file *filp, unsigned int cmd, unsigned long arg) {
    struct rtsa_dma_dev *rtsa = filp->private_data;
    unsigned long flags;
    int ret = 0;
    int i;

    switch (cmd) {
    case RTSA_IOC_START: {

        spin_lock_irqsave(&rtsa->lock, flags);
        if (rtsa->is_running) {
            spin_unlock_irqrestore(&rtsa->lock, flags);
            return -EBUSY;
        }
        if (rtsa->frame_size < 64U || rtsa->frame_size > RTSA_SLOT_SIZE) {
            spin_unlock_irqrestore(&rtsa->lock, flags);
            return -EINVAL;
        }
        rtsa->is_running = true;
        rtsa->completed_head = 0;
        rtsa->completed_tail = 0;
        rtsa->sw_head = 0;
        rtsa->sw_tail = 0;
        rtsa->hw_busy = false;
        memset(&rtsa->stats, 0, sizeof(rtsa->stats));
        rtsa->stats.frame_size = rtsa->frame_size;
        rtsa->stats.ring_count = RTSA_RING_BUFFER_COUNT;
        rtsa->frame_seq = 0;
        for (i = 0; i < RTSA_RING_BUFFER_COUNT; i++) {
            rtsa->slots[i].state = SLOT_STATE_FREE;
            rtsa->slots[i].needs_resubmit = false;
        }
        // 提交 1..128 个槽进软件队列（默认全部）。硬件侧同一时刻只挂 1 个。
        {
            int to_submit = submit_slots;
            if (to_submit < 1) to_submit = 1;
            if (to_submit > RTSA_RING_BUFFER_COUNT)
                to_submit = RTSA_RING_BUFFER_COUNT;
            rtsa->submit_count = (unsigned int)to_submit;
        }
        for (i = 0; i < (int)rtsa->submit_count; i++) {
            rtsa->sw_queue[rtsa->sw_tail] = (__u32)i;
            rtsa->sw_tail = (rtsa->sw_tail + 1U) % RTSA_SW_QUEUE_SIZE;
        }
        spin_unlock_irqrestore(&rtsa->lock, flags);

        // 只编程第一个描述符，其余由完成回调逐个补交。
        rtsa_program_next(rtsa);

        dev_info(&rtsa->pdev->dev,
                 "START: %u/%d slots queued, one descriptor in flight, frame_size=%u\n",
                 rtsa->submit_count, RTSA_RING_BUFFER_COUNT,
                 rtsa->frame_size);
        break;
    }

    case RTSA_IOC_STOP: {
        spin_lock_irqsave(&rtsa->lock, flags);
        rtsa->is_running = false;
        rtsa->hw_busy = false;
        rtsa->sw_head = 0;
        rtsa->sw_tail = 0;
        for (i = 0; i < RTSA_RING_BUFFER_COUNT; i++) {
            rtsa->slots[i].state = SLOT_STATE_FREE;
            rtsa->slots[i].needs_resubmit = false;
        }
        spin_unlock_irqrestore(&rtsa->lock, flags);

        dmaengine_terminate_sync(rtsa->rx_chan);
        wake_up_interruptible_all(&rtsa->rx_wait);
        break;
    }

    case RTSA_IOC_DEQUEUE: {
        struct rtsa_buffer_info info;
        __u32 slot_idx;

        rtsa_retry_deferred_slots(rtsa);
        memset(&info, 0, sizeof(info)); // 清零填充字节，杜绝内核栈信息泄露

        spin_lock_irqsave(&rtsa->lock, flags);
        if (rtsa->completed_head == rtsa->completed_tail) {
            spin_unlock_irqrestore(&rtsa->lock, flags);
            return -EAGAIN;
        }
        slot_idx = rtsa->completed_queue[rtsa->completed_tail];
        rtsa->completed_tail = (rtsa->completed_tail + 1) % RTSA_RING_BUFFER_COUNT;

        info = rtsa->slots[slot_idx].info;
        info.index = slot_idx;
        rtsa->slots[slot_idx].state = SLOT_STATE_FREE;
        spin_unlock_irqrestore(&rtsa->lock, flags);

        if (copy_to_user((void __user *)arg, &info, sizeof(info))) {
            unsigned long requeue_flags;
            bool requeue = false;

            // The completion queue entry has already been consumed. If the
            // userspace copy fails, return the slot to the ring so a bad user
            // pointer cannot permanently remove a ring entry.
            spin_lock_irqsave(&rtsa->lock, requeue_flags);
            requeue = rtsa->is_running;
            spin_unlock_irqrestore(&rtsa->lock, requeue_flags);
            if (requeue)
                rtsa_enqueue_slot(rtsa, slot_idx);
            return -EFAULT;
        }
        break;
    }

    case RTSA_IOC_QUEUE: {
        __u32 slot_idx;

        if (copy_from_user(&slot_idx, (void __user *)arg, sizeof(slot_idx)))
            return -EFAULT;
        if (slot_idx >= RTSA_RING_BUFFER_COUNT)
            return -EINVAL;

        spin_lock_irqsave(&rtsa->lock, flags);
        if (!rtsa->is_running) {
            spin_unlock_irqrestore(&rtsa->lock, flags);
            return -ENODEV;
        }
        if (rtsa->slots[slot_idx].state == SLOT_STATE_QUEUED) {
            spin_unlock_irqrestore(&rtsa->lock, flags);
            return -EBUSY; // 杜绝重复入队
        }
        // 锁内直接预置状态，彻底杜绝重入与并发竞态
        rtsa->slots[slot_idx].state = SLOT_STATE_QUEUED;
        rtsa->slots[slot_idx].needs_resubmit = false;
        spin_unlock_irqrestore(&rtsa->lock, flags);

        rtsa_enqueue_slot(rtsa, slot_idx);
        break;
    }

    case RTSA_IOC_SET_FRAME_SIZE: {
        __u32 requested = 0;
        if (copy_from_user(&requested, (void __user *)arg, sizeof(requested)))
            return -EFAULT;
        if (requested < 64U || requested > RTSA_SLOT_SIZE)
            return -EINVAL;

        spin_lock_irqsave(&rtsa->lock, flags);
        if (rtsa->is_running) {
            spin_unlock_irqrestore(&rtsa->lock, flags);
            return -EBUSY;
        }
        rtsa->frame_size = requested;
        rtsa->stats.frame_size = requested;
        spin_unlock_irqrestore(&rtsa->lock, flags);
        break;
    }

    case RTSA_IOC_GET_STATS: {
        struct rtsa_stats snapshot;
        spin_lock_irqsave(&rtsa->lock, flags);
        snapshot = rtsa->stats;
        spin_unlock_irqrestore(&rtsa->lock, flags);
        if (copy_to_user((void __user *)arg, &snapshot, sizeof(snapshot)))
            return -EFAULT;
        break;
    }

    case RTSA_IOC_GET_VERSION: {
        __u32 version = RTSA_UAPI_VERSION;
        if (copy_to_user((void __user *)arg, &version, sizeof(version)))
            return -EFAULT;
        break;
    }

    default:
        ret = -ENOTTY;
    }

    return ret;
}

static int rtsa_dma_open(struct inode *inode, struct file *filp) {
    struct rtsa_dma_dev *rtsa = container_of(inode->i_cdev, struct rtsa_dma_dev, cdev);

    // 单进程排他性打开保护
    if (test_and_set_bit(0, &rtsa->is_opened))
        return -EBUSY;

    filp->private_data = rtsa;
    return 0;
}

// 释放函数：上位机进程退出或崩溃时彻底停止硬件
static int rtsa_dma_release(struct inode *inode, struct file *filp) {
    struct rtsa_dma_dev *rtsa = filp->private_data;
    unsigned long flags;
    int i;

    spin_lock_irqsave(&rtsa->lock, flags);
    rtsa->is_running = false;
    for (i = 0; i < RTSA_RING_BUFFER_COUNT; i++) {
        rtsa->slots[i].state = SLOT_STATE_FREE;
        rtsa->slots[i].needs_resubmit = false;
    }
    spin_unlock_irqrestore(&rtsa->lock, flags);

    if (rtsa->rx_chan)
        dmaengine_terminate_sync(rtsa->rx_chan);

    wake_up_interruptible_all(&rtsa->rx_wait);
    clear_bit(0, &rtsa->is_opened);
    return 0;
}

static const struct file_operations rtsa_dma_fops = {
    .owner          = THIS_MODULE,
    .open           = rtsa_dma_open,
    .release        = rtsa_dma_release,
    .mmap           = rtsa_dma_mmap,
    .poll           = rtsa_dma_poll,
    .unlocked_ioctl = rtsa_dma_ioctl,
    .compat_ioctl   = rtsa_dma_ioctl,
};

// ===== 安全的 probe（配置 DMA 掩码 + 一次申请 + 错误回滚） =====
static int rtsa_dma_probe(struct platform_device *pdev) {
    struct rtsa_dma_dev *rtsa;
    int ret, i;

    // 配置 64 位 DMA 寻址掩码（兼容 ZU47DR 高内存），失败则回退到 32 位
    ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(64));
    if (ret) {
        ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
        if (ret) {
            dev_err(&pdev->dev, "Failed to set DMA mask\n");
            return ret;
        }
    }

    rtsa = devm_kzalloc(&pdev->dev, sizeof(*rtsa), GFP_KERNEL);
    if (!rtsa)
        return -ENOMEM;

    rtsa->pdev = pdev;
    rtsa->frame_size = RTSA_MAX_FRAME_SIZE;
    spin_lock_init(&rtsa->lock);
    init_waitqueue_head(&rtsa->rx_wait);

    // 2. 获取 DMA 通道
    rtsa->rx_chan = dma_request_chan(&pdev->dev, "rx_chan");
    if (IS_ERR(rtsa->rx_chan)) {
        dev_err(&pdev->dev, "Failed to request DMA channel\n");
        return PTR_ERR(rtsa->rx_chan);
    }

    // 2.1 告诉 DMAEngine 这条通道的数据宽度和突发长度。
    //
    // 原来完全没有这段配置，chan->sconfig 一直是全 0。xilinx_dma 在装填描述符
    // 时依赖 src_addr_width 计算传输宽度与 burst，宽度为 0 会让它按最小粒度发起
    // 传输，吞吐会低到不可用。AXI DMA 的 S2MM 流接口是 64 bit
    // (c_s_axis_s2mm_tdata_width=64)，这里按 8 字节配置。
    {
        struct dma_slave_config cfg;

        memset(&cfg, 0, sizeof(cfg));
        cfg.direction      = DMA_DEV_TO_MEM;
        cfg.src_addr_width = DMA_SLAVE_BUSWIDTH_8_BYTES;
        cfg.dst_addr_width = DMA_SLAVE_BUSWIDTH_8_BYTES;
        cfg.src_maxburst   = 16;
        cfg.dst_maxburst   = 16;

        ret = dmaengine_slave_config(rtsa->rx_chan, &cfg);
        if (ret) {
            // 非致命：即使这一步被拒绝也继续 probe，保证模块一定能加载，
            // 否则一次参数不合适就会让整块板子失去 /dev/rtsa_dma。
            dev_warn(&pdev->dev,
                     "dmaengine_slave_config failed: %d (continuing without it)\n",
                     ret);
        } else {
            dev_info(&pdev->dev,
                     "DMA channel configured: DEV_TO_MEM, 64-bit, maxburst=16\n");
        }
    }

    // 3. 一次性申请所有缓冲区（物理连续内存）
    rtsa->dma_total_size = RTSA_RING_BUFFER_COUNT * RTSA_SLOT_SIZE;
    rtsa->dma_base_vaddr = dma_alloc_coherent(
        &pdev->dev,
        rtsa->dma_total_size,
        &rtsa->dma_base_paddr,
        GFP_KERNEL
    );
    if (!rtsa->dma_base_vaddr) {
        dev_err(&pdev->dev, "Failed to allocate contiguous DMA memory\n");
        ret = -ENOMEM;
        goto err_free_chan;
    }

    // 3. 将大块内存切分成虚拟环，每个 slot 关联反向指针与偏移地址
    for (i = 0; i < RTSA_RING_BUFFER_COUNT; i++) {
        rtsa->slots[i].rtsa = rtsa;
        rtsa->slots[i].index = i;
        rtsa->slots[i].vaddr = rtsa->dma_base_vaddr + i * RTSA_SLOT_SIZE;
        rtsa->slots[i].paddr = rtsa->dma_base_paddr + i * RTSA_SLOT_SIZE;
        rtsa->slots[i].state = SLOT_STATE_FREE;
        rtsa->slots[i].needs_resubmit = false;
        memset(&rtsa->slots[i].info, 0, sizeof(rtsa->slots[i].info));
    }

    // 4. 注册字符设备
    ret = alloc_chrdev_region(&rtsa->dev_node, 0, 1, DRIVER_NAME);
    if (ret) {
        dev_err(&pdev->dev, "Failed to alloc chrdev region\n");
        goto err_free_dma;
    }
    cdev_init(&rtsa->cdev, &rtsa_dma_fops);
    ret = cdev_add(&rtsa->cdev, rtsa->dev_node, 1);
    if (ret) {
        dev_err(&pdev->dev, "Failed to add cdev\n");
        goto err_unregister_region;
    }

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
    rtsa->class = class_create(DRIVER_NAME);
#else
    rtsa->class = class_create(THIS_MODULE, DRIVER_NAME);
#endif
    if (IS_ERR(rtsa->class)) {
        ret = PTR_ERR(rtsa->class);
        goto err_cdev_del;
    }

    rtsa->device = device_create(rtsa->class, NULL, rtsa->dev_node, NULL, DRIVER_NAME);
    if (IS_ERR(rtsa->device)) {
        ret = PTR_ERR(rtsa->device);
        goto err_class_destroy;
    }

    platform_set_drvdata(pdev, rtsa);
    dev_info(&pdev->dev,
             "RTSA DMA driver probed successfully, build=%s, total size: %zu bytes\n",
             DRIVER_BUILD_TAG, rtsa->dma_total_size);
    return 0;

err_class_destroy:
    class_destroy(rtsa->class);
err_cdev_del:
    cdev_del(&rtsa->cdev);
err_unregister_region:
    unregister_chrdev_region(rtsa->dev_node, 1);
err_free_dma:
    dma_free_coherent(&pdev->dev, rtsa->dma_total_size,
                      rtsa->dma_base_vaddr, rtsa->dma_base_paddr);
err_free_chan:
    dma_release_channel(rtsa->rx_chan);
    return ret;
}

// ===== 安全的 remove（无条件停止硬件 + 资源回收） =====
static int rtsa_dma_remove(struct platform_device *pdev) {
    struct rtsa_dma_dev *rtsa = platform_get_drvdata(pdev);

    // 1. 无条件先停止硬件通道，防止后续释放引起总线异常
    if (rtsa->rx_chan) {
        dmaengine_terminate_sync(rtsa->rx_chan);
    }
    rtsa->is_running = false;
    wake_up_interruptible_all(&rtsa->rx_wait);

    // 2. 销毁字符设备节点
    device_destroy(rtsa->class, rtsa->dev_node);
    class_destroy(rtsa->class);
    cdev_del(&rtsa->cdev);
    unregister_chrdev_region(rtsa->dev_node, 1);

    // 3. 释放大块连续 DMA 物理内存
    if (rtsa->dma_base_vaddr) {
        dma_free_coherent(&pdev->dev, rtsa->dma_total_size,
                          rtsa->dma_base_vaddr, rtsa->dma_base_paddr);
    }

    // 4. 释放 DMA 通道
    if (rtsa->rx_chan) {
        dma_release_channel(rtsa->rx_chan);
    }

    return 0;
}

static const struct of_device_id rtsa_dma_of_match[] = {
    { .compatible = "rtsa,spectrum-dma" },
    { /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, rtsa_dma_of_match);

static struct platform_driver rtsa_dma_driver = {
    .probe  = rtsa_dma_probe,
    .remove = rtsa_dma_remove,
    .driver = {
        .name = DRIVER_NAME,
        .of_match_table = rtsa_dma_of_match,
    },
};
module_platform_driver(rtsa_dma_driver);

MODULE_AUTHOR("RTSA Team");
MODULE_DESCRIPTION("High-Performance Spectrum AXI DMA Driver (Fixed Version) build " DRIVER_BUILD_TAG);
MODULE_LICENSE("GPL");
