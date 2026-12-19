# QtIM - 即时通讯与私有云盘

基于 C++11 / Qt 5.14 的 C/S 双端项目：客户端是 Qt Widgets 桌面程序，服务端是 Qt 控制台程序 + MySQL，提供好友聊天与按用户隔离的私有文件空间。

## 实现状态

| 模块 | 状态 | 说明 |
| --- | --- | --- |
| 注册 / 登录 / 好友 / 聊天 | ✅ 已实现 | 自定义 PDU 协议，服务端转发 |
| 心跳保活 + 自动重连 | ✅ 已实现 | 客户端 25s 心跳、3 次无响应判死、指数退避重连并静默重登；服务端 90s 未活动清理 |
| SHA-256 秒传 | ✅ 已实现 | 上传前算指纹，服务端按 `file.hash` 命中即直接落用户目录 |
| 分片上传（4MB × 4 并发） | ✅ 已实现 | 客户端 `QThreadPool` 并发读盘组包，服务端按 offset 写入 `.part` |
| 断点续传 | ✅ 已实现 | 位图随 `upload_task` 表持久化，重连 / 服务端重启后可续传 |
| 同内容智能共享 | ✅ 已实现 | 同一 hash 只传一份；后到者挂共享等待，发起者掉线后自动移交任务 |
| 多用户并发上传隔离 | ✅ 已实现 | 一个任务多个参与者，完成后各自生成一条 `user_file` 记录 |
| 文件下载 | 🚧 设计中 | 当前只做了上传方向，下载复用同一套分片 + 位图思路 |
| 跨设备断点续传 | 🚧 设计中 | 断点绑定在服务端 `.part` 上，跨设备需要额外校验本地文件指纹 |

## 功能特性

### 即时通讯
- 用户注册、登录、在线用户列表、加好友 / 删好友 / 实时单聊
- 长连接 + 心跳：客户端每 25s 发一次心跳，连续 3 次无回包判定链路失效
- 断线自动重连：1s 起指数退避 + 随机抖动，封顶 30s；重连成功后自动重新登录并刷新好友与文件列表

### 私有云盘
- 目录创建、文件列表、删除、重命名、移动（目录移动会级联更新库里的路径前缀）
- 上传：SHA-256 秒传 → 分片并发上传 → 服务端校验后落库
- 存储：内容寻址，同一份内容在磁盘上只有一份，`ref_count` 归零才删物理文件

## 技术栈

- **框架**：Qt 5.14.2（Widgets / Network / Sql），MinGW 7.3 64bit
- **语言**：C++11
- **数据库**：MySQL（`user_info` / `friend` / `file` / `user_file` / `upload_task`）
- **网络**：TCP 长连接，自定义 PDU 协议（`sizeof(PDU) = 76`）

## 核心设计

### 1. PDU 协议与粘包处理

```cpp
struct PDU {
    uint uiTotalLen;   // 总长度 = sizeof(PDU) + uiMsgLen
    uint uiMsgLen;     // 变长区长度
    uint uiType;       // 消息类型
    char caData[64];   // 定长参数区
    char caMsg[];      // 变长区
};
```

- 收包统一走 `QByteArray buff`：够一个包头就读 `uiTotalLen`，不够就 `break` 等下一次 `readyRead`，凑齐整包再分发，天然解决粘包 / 半包。
- 双端都做长度合法性校验：`uiTotalLen < sizeof(PDU)` 或 `> 8MB` 直接断连，避免畸形包撑爆缓冲。
- 多字节字段统一用 `pduWriteInt / pduReadInt64` 显式 `memcpy`，不把裸缓冲强转成结构体，规避对齐与别名问题。

### 2. 心跳与重连

| 参数 | 值 | 取值理由 |
| --- | --- | --- |
| 心跳间隔 | 25s | NAT / 中间设备常见 60~120s 空闲超时的一半 |
| 判死阈值 | 连丢 3 次 | 约 75s，允许偶发丢包 |
| 服务端清理 | 90s 无任何数据 | 与客户端判死窗口对齐，避免两端状态不一致 |

重连采用指数退避 + 抖动（1→2→4…30s，抖动为当前间隔的 1/5），防止服务端重启瞬间所有客户端同时回连造成雪崩。

### 3. 上传链路

```
客户端                                      服务端
  │ 1. 本地算 SHA-256（1MB 增量读，不整读）      │
  │ ── CHECK_FILE(hash, size, 目标路径) ────▶ │ 查 file 表
  │ ◀── result = 1 秒传 ───────────────────── │ 命中且物理文件在 → 直接写 user_file
  │ ◀── result = 2 共享 ───────────────────── │ 已有同 hash 任务在传 → 挂等待，等通知
  │ ◀── result = 0 需上传 + 位图 ──────────── │ 新建 / 复用任务，返回已完成分片位图
  │ ── CHUNK(uploadId, seq, offset, data) ─▶ │ 按 offset 写 .tmp/<hash>.part 并置位
  │ ◀── CHUNK_REPOND(seq, result) ─────────── │ 失败可重试，最多 3 次
  │                                           │ 位图满 → 重算 hash 校验
  │ ◀── DONE_REPOND(result) ───────────────── │ 归档到 .store/xx/<hash>，写 file / user_file
```

- **分片 4MB、并发 4**：单包上限 8MB，4MB 既能让单次 `write` 保持在几十毫秒量级，也不至于让并发读盘把磁盘打满。
- **客户端多线程只做读盘**：`HashTask`、`ShardTask` 都是 `QRunnable`，跑在 `UploadTask` 自己的 `QThreadPool` 里，组好 PDU 后通过 `QueuedConnection` 交给主线程发送；网络写始终在主线程，避免 `QTcpSocket` 跨线程使用。
- **服务端校验 hash**：落库前把 `.part` 重算一遍 SHA-256 与客户端上报值比对，防止秒传链路上出现错误命中。

### 4. 断点续传与任务移交

- `upload_task` 表持久化 `bitmap / chunk_size / total_chunks / owner / participants`，`.part` 留在 `.tmp`；两者都在，续传就能接上。
- 客户端重发同一文件时，`CHECK_FILE` 直接拿回带位图的响应，只补缺口分片。
- 发起者掉线：服务端把任务移交给仍在线的参与者，推 `TAKEOVER_FORWARD`（带位图），对方按位图继续传；无人可接则挂起，位图已落库。
- 已写过的分片重复上报是幂等的（按 offset 覆盖写 + 位图去重），不怕重传。

### 5. 存储模型

```
filesys/
├── <用户名>/                     # 用户可见目录树（只有目录真实存在）
├── .tmp/<hash>.part              # 上传中的临时文件
└── .store/<hash前两位>/<hash>     # 内容寻址的唯一物理文件
```

- `file`：一份内容一条记录（`hash` 唯一、`ref_count` 引用计数、`store_path`）。
- `user_file`：用户视角的一条文件（`user_id + dir + name` 唯一），指向 `file.id`。
- 删除 / 移动 / 重命名只改 `user_file`；`ref_count` 归零时才删物理文件。
- 所有路径在服务端做前缀校验，只允许操作 `filesys/<登录用户>/` 下的内容，防止 `../` 越权。

## 项目结构

```
QT/
├── Client/
│   ├── client.*        # 连接管理、心跳、重连、消息路由
│   ├── uploadtask.*    # HashTask / ShardTask / UploadTask（分片并发 + 位图）
│   ├── file.*          # 文件页：上传入口、进度对话框、目录操作
│   ├── reshandle.*     # 响应分发到 UI
│   ├── friend.* chat.* index.* onlineuser.*
│   └── protocol.*      # 协议定义（与 Server 完全一致）
├── Server/
│   ├── mytcpserver.*   # 连接表、心跳扫描、消息转发
│   ├── mytcpsocket.*   # 单连接收包 / 分发
│   ├── uploadtask.*    # 上传任务管理器：秒传、分片落盘、移交、清理
│   ├── operatedb.*     # MySQL 访问（含建表）
│   ├── reshandle.*     # 业务处理
│   └── protocol.*      # 与 Client 同一份文件
└── socket.config       # IP / 端口 / 存储根目录
```

## 快速开始

### 环境要求
- Qt 5.14+（Widgets / Network / Sql）
- MySQL 5.7+，库名 `mydb1011`（连接信息在 `Server/operatedb.cpp`，按需修改）
- 需要 MySQL 驱动插件 `qsqlmysql`

### 编译运行
```bash
# 服务端
cd Server && qmake && mingw32-make -j4

# 客户端
cd Client && qmake && mingw32-make -j4
```

启动顺序：先起 MySQL → 起 Server → 起 Client。表结构由服务端启动时 `ensureSchema()` 自动创建。

## 已知限制

- 服务端是单线程事件循环，分片写盘与落库前的 hash 校验都是同步 IO；大文件校验会短暂阻塞事件循环，后续应挪到工作线程。
- 只有上传链路，下载方向还没实现。
- 登录态只存在内存（连接对象上），没有 token 机制；重连后靠重新登录恢复。
- 数据库账号、存储根目录目前写死在代码 / qrc 里，没有做配置外置。
- 只在 Windows + MinGW 下编译验证过，未在 Linux / macOS 实测。
- 没有做过性能压测，上面的参数是按经验取值，不是实测结论。

## DesignCore 目录（面试文档技术点的代码对照与自测）

`DesignCore/` 是一套独立的控制台验证程序，对应《云盘项目核心设计与面试问答详解.md》中的主要技术点，**不修改也不接入上面的 Client / Server 工程**：

- 帧协议与粘包解码（`framecodec`）、PBKDF2 口令存储与 token 哈希 + 通道绑定（`security`）、持有证明挑战/校验（`proofservice`）
- acceptedOffset / durableOffset 两级进度 + epoch、credit 流控与有界队列（`progress`）、DRR 公平调度（`scheduler`）
- staging → 校验 → 内容寻址幂等发布、孤儿扫描、按 key 固定 worker 的 `StorageExecutor`（`storage`）
- 客户端上传状态机（`uploadstatemachine`）、服务端单线程所有者协调器与旧 epoch 丢弃（`uploadcoordinator`）
- MySQL 五表 schema、事务行锁 / 版本乐观锁 / 配额 / 同名冲突策略 / 幂等 finalize / 孤儿对账（`repository` + `schema.sql`）

构建方式见 `DesignCore/README.md`（在独立构建目录 out-of-source 编译，产物 `DesignCoreTests.exe`，自带 300 项断言自测）。
