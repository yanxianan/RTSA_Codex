# PL 帧边界与配置提交仿真验证

日期：2026-11-17
脚本：`tests/pl/run_frame_builder_contract.sh`
测试台：`tests/pl/tb_frame_builder_contract.sv`

## 1. 为什么要做这个

2026-11-08 的板端记录里有一条关键现象：

```text
配置 commit 一直停在 config_busy=1，说明 pl_config_latch 等不到帧边界，
spectrum_frame_builder 很可能卡在 HEADER/PAYLOAD 中间。
```

当时只能靠推测。这个测试台把 `spectrum_frame_builder` 和 `pl_config_latch`
两个纯 Verilog 模块单独拉出来，人为制造各种下游条件，直接看
`frame_idle` / `frame_complete` / `config_busy` / `cfg_hold` 的实际行为。

不需要 Vivado 工程、不需要 IP、不需要板子，全程约 5 秒。

## 2. 运行

```sh
./tests/pl/run_frame_builder_contract.sh
```

脚本内部是三次 xsim 调用（`xvlog` 两次 → `xelab` → `xsim`），详见
`tests/pl/README.md`。注意 RTL 必须按 Verilog-2001 编译：模块里有个寄存器叫
`sequence`，在 SystemVerilog 里是关键字，加 `-sv` 会直接报语法错。

## 3. 覆盖的四个场景

| 场景 | 动作 | 断言 |
|---|---|---|
| A 正常成帧 | 默认配置，下游一直 ready | 264 拍、2112 字节；magic/flags/frame_bytes/sequence/center/span/window·accum·trace·bins/epoch·unit·format·cal 全字段；`tkeep=FF`；`tlast` 落在第 264 拍；payload 非全零 |
| B 空闲提交 | 成帧器 idle 时 commit | 提交立即完成（`config_busy` 不滞留），下一帧携带新 epoch/center |
| C 帧中提交 | 帧传输到一半时 commit | `config_busy=1`、`cfg_hold=1`；当前帧仍用旧 epoch；帧结束（`frame_complete`）后配置才生效；下一帧用新 epoch |
| D 下游停摆 | `m_axis_tready=0` 时成帧，再 commit | `config_busy` 持续为 1（≥200 拍）；恢复 tready 后帧完成、`config_busy` 清零、配置生效 |

实测输出：

```text
PASS: 35 checks, 6 frames, busy_cycles=2263 hold_cycles=2263
```

## 4. 结论：`config_busy=1` 说明什么

`pl_config_latch` 的边界判据是：

```verilog
wire frame_boundary = frame_idle || frame_complete;
```

`frame_idle = (state == ST_IDLE)`，`frame_complete = (state == ST_DONE)`。也就是说：

- 如果成帧器**根本没开始**（没有 FFT 数据），它在 ST_IDLE，`frame_idle=1`，
  commit 会立刻完成，**不会**出现 `config_busy=1`；
- 只有当成帧器**已经开始组帧、但走不到 ST_DONE** 时，两个信号同时为 0，
  `S_WAIT` 才会永久停留，`config_busy` 一直为 1。

成帧器进入 ST_HEADER 的条件是 `s_axis_tvalid && !cfg_hold`，而它一旦进入
HEADER，就必须等 `m_axis_tready` 才能发出去。所以板端 `config_busy=1`
可以直接反推出两条信息：

1. **FFT/max-hold 已经在出数**（否则不会进 HEADER）；
2. **卡在成帧器下游**——要么 AXIS FIFO 满，要么 AXI DMA 没在收（没启动、
   描述符耗尽、或 IRQ 未使能导致描述符不回收）。

这与 2026-11-08 记录里"加载 bitstream 会清掉 AXI DMA 的 IRQ 使能位，必须重新
`insmod`"完全吻合：IRQ 没使能 → 描述符不回收 → FIFO 满 → 成帧器停在 HEADER →
`config_busy` 卡住。

**排查顺序**（上板时）：先确认 `/dev/rtsa_dma` 已 `START` 且在 `DEQUEUE`，
再看 `RTSA_IOC_GET_STATS` 的 `completed_frames` 是否在涨，最后才怀疑 RTL。

## 5. 已知限制与后续

当前 `pl_config_latch` 在 `S_WAIT` 里**没有超时**。只要下游停摆，
PS 侧看到的就是永久 `config_busy=1`，只能靠重启采集恢复。

可选改进（尚未实现，需连同寄存器映射一起改）：

- 增加一个边界等待超时（例如 2²⁰ 个 `logic_clk`），超时后**放弃本次提交**
  （保留旧配置、`cfg_hold` 归零），并置一个只读状态位，让 PS 能区分
  "配置在等边界" 和 "下游停摆"；
- 或把 `frame_idle` 的含义改成"成帧器可以接收新配置"（在 HEADER 等待
  `tready` 时也为真），但这样会在帧中途改配置，必须保证只改不影响已发送
  帧头语义的字段。

两条都要重新综合、重新跑本测试台，并补一条超时用例。

## 6. 2026-11-18：`config_busy=1` 的真正根因（已修复）

第 4 节把 `config_busy=1` 解释为"成帧器已进入 HEADER 却等不到 `tready`"，方向
是对的，但没回答"为什么一次反压会变成永久停摆"。上板实测（`fifo=3`、
`state=2`、每次加载 bitstream 只出 7 帧）之后，用 `tb_frame_builder_stall.sv`
在 xsim 里把机理复现并钉死了。

### 机理

`spectrum_frame_builder` 内部的 log 暂存 FIFO 只有 16 项，而 `log_magnitude`
是 **13 级流水**（`valid_s1..s12` 加 `m_valid` 寄存器）：

```verilog
wire log_ready  = (fifo_count < 8);      // 输入侧节流
wire fifo_write = log_valid && (fifo_count < 16);   // 满了直接丢，不报错
```

`tready` 在 `fifo_count >= 8` 时关闭，但此时流水线里还有 13 个值在飞，它们照样
落地 → `fifo_count` 直接顶到 16 → 后续的值被 `fifo_write` **静默丢弃**。而帧长
是按 `input_count` 计的，丢值不会回补。

一帧 1024 个 bin 本来正好切成 256 个 4-bin beat。丢 1 个就变成 1023，
打完 255 个 beat 后剩 3 个：

```verilog
wire payload_phase = (state == ST_PAYLOAD) && (fifo_count >= 4);  // 3 < 4，永远不成立
assign s_axis_tready = (state == ST_PAYLOAD) && !input_done && log_ready;  // input_done 已置位
```

状态机停在 `ST_PAYLOAD`，既不收也不发，没有超时。于是：

- `frame_idle=0`、`frame_complete` 永不置位 → `pl_config_latch` 永久等待 →
  `config_busy=1`，**连"改配置重配"这条恢复路径也被锁死**；
- `s_axis_tready=0` → `fft_max_hold` 输出堵塞 → FFT 堵塞 → FFT 输入 FIFO
  常驻 ≥1024 → 准入余量为零 → 100 % 拒帧（约 38.1 k/s）。

### 为什么每次加载 bitstream 必然触发

`fpgautil` 要 233 ms，这期间 PL 已经在满速产帧，而 DMA 驱动还没 `insmod`。
下游 AXIS FIFO 只有 2048 beat（7.76 帧），200 µs 就填满 → 成帧器立刻停在第 8
帧中间 → 丢值 → 死锁。**所以"恰好 7 帧"不是巧合，是 FIFO 容量。**

### 修复

```verilog
localparam integer LOG_FIFO_DEPTH   = 64;
localparam integer LOG_PIPE_LATENCY = 13;
localparam integer LOG_READY_LIMIT  = LOG_FIFO_DEPTH - 2 * LOG_PIPE_LATENCY;  // 38
```

1. 暂存 FIFO 16 → 64 项，节流阈值按"留足两倍流水深度"取 38，`fifo_write`
   永不触发，丢值路径消失；
2. 尾部兜底：`payload_phase` 允许在 `input_done` 且流水排空（31 拍）后，
   用 0 补齐最后一个不足 4 项的 beat，保证 `beat_count` 一定能走到 256、
   状态机一定能进 `ST_DONE`。正常情况下这条路径不会触发。

### 验证

```text
旧 RTL：FAIL B/C/D/E/F/G -- no tlast (beats=262 fifo=3 state=2)，永不恢复
新 RTL：PASS 9 个场景（标称 / 40 拍 / 300 拍 / 连续三次 / 尾部 / 帧头反压）
        PASS staging FIFO peak occupancy 52 / 64
```

原有的 `tb_frame_builder_contract` 35 项契约仍然全过（`config_busy` 在反压期间
保持为 1、帧结束后自动清零的行为不变）。

### 遗留

`pl_config_latch` 的 `S_WAIT` 仍然没有超时（第 5 节）。但现在成帧器不会再永久
停摆，超时的必要性从"救命"降为"兜底"，可以留到下一版一起做。
