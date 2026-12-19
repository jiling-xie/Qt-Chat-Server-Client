# DesignCore —— 面试文档主要技术点的代码对照与自测

本目录对应《云盘项目核心设计与面试问答详解.md》里的主要技术点，是一套**独立、可编译、可运行**的控制台验证程序（产物 `DesignCoreTests.exe`）。
它不修改也不接入原 QtIM 的 `Client/`、`Server/` 工程，只把文档中描述的核心机制用最小可运行的 C++/Qt 代码落下来，配合自测断言辅助理解与面试复盘。

## 模块与技术点对照

| 源码文件 | 对应文档章节 | 实现的技术点 | 自测关注点 |
| --- | --- | --- | --- |
| `src/framecodec.h/.cpp` | 5.2~5.6 | 24 字节显式帧头、大端 `BinaryWriter/BinaryReader`、`FrameDecoder` 半包/粘包处理、非法帧头拒绝 | 分片喂入、两帧黏连、magic/version/flags/headerSize/payloadSize 校验、超大长度不分配 |
| `src/security.h/.cpp` | 6.1 / 6.2 / 4.5 | PBKDF2-HMAC-SHA256 口令存储、常量时间比较、会话 token 只存哈希、控制/数据通道绑定 | 口令校验、篡改/过期/撤销拒绝、DATA_BIND 必须先绑定控制通道 |
| `src/proofservice.h/.cpp` | 6.5~6.7 | 持有证明：随机区间 + 一次性 nonce、一次性挑战、过期、小文件跳过 | 正确通过、重放拒绝、错误用户拒绝、过期拒绝、内容篡改拒绝、小文件不创建挑战 |
| `src/progress.h/.cpp` | 8 / 8.1 / 8.2 / 9 / 16.6 | `acceptedOffset` 与 `durableOffset` 两级进度、`epoch`、`CreditWindow`、`BoundedQueue` 有界队列 | 顺序接收、重复重传幂等、禁止跳跃、checkpoint 阈值、旧 epoch 回退与丢弃、credit 耗尽/归还、队列满返回 false |
| `src/scheduler.h/.cpp` | 10 / 13.3 | 客户端多任务 DRR 轮转公平调度 | 等 quantum 交替、大块发送者被降频、小块不饿死、不可发送跳过、全部不可发送返回 -1 |
| `src/storage.h/.cpp` | 3.3 / 12 / 13.2 / 16.5 / 21.7 | `BlobStore` staging → fsync → 完整 SHA-256/大小校验 → 内容寻址幂等发布；孤儿扫描；`StorageExecutor` 按 key 稳定哈希固定 worker | 3 片写入后发布、重复发布幂等、校验失败保留 staging、截断恢复、孤儿检测、同 key 任务同线程且 FIFO、队列满 submit 返回 false |
| `src/uploadstatemachine.h/.cpp` | 10.1 | 客户端上传状态机（Queued→Hashing→InitPending→ProofPending/Uploading→…→Completed/Failed） | 合法路径、瞬时上传完成、证明失败回退、暂停恢复、非法转移不改状态、终态不再接受事件 |
| `src/uploadcoordinator.h/.cpp` | 13.1 / 13.2 / 21.1 | 服务端单线程所有者 `UploadCoordinator`：捕获 epoch 提交 checkpoint，完成队列回投，旧 epoch 结果丢弃 | 正常推进 durable、断线后 accepted 回退、旧 epoch 完成结果被丢弃并计数、重传后继续推进到完成 |
| `src/repository.h/.cpp` + `schema.sql` | 11 / 12 / 附录 A | MySQL 五张表、事务 + `SELECT ... FOR UPDATE`、`version` 乐观锁、配额预检与终检、同名 Reject/Replace/KeepBoth、blob 内容幂等、finalize 幂等、孤儿对账 | 见 `tests/main.cpp` 的 `testRepository()` |
| `tests/main.cpp` | 16 / 附录 A | 以上全部模块的断言自测（共 300 项） | `[PASS]` / `[FAIL]` 逐项输出与汇总 |

## 构建与运行（Windows + MinGW）

```powershell
# 1. 准备构建目录（out-of-source，构建产物不进仓库）
New-Item -ItemType Directory -Force -Path C:\Temp\designcore | Out-Null
cd C:\Temp\designcore

# 2. 把 Qt 和 MinGW 加进 PATH 后生成 Makefile 并编译
$env:Path = "D:\app\QT\5.14.2\mingw73_64\bin;D:\app\QT\Tools\mingw730_64\bin;" + $env:Path
& "D:\app\QT\5.14.2\mingw73_64\bin\qmake.exe" "D:\project\QT\DesignCore\DesignCore.pro"
& "D:\app\QT\Tools\mingw730_64\bin\mingw32-make.exe" -j4

# 3. 运行自测
#    如果 QMYSQL 报 caching_sha2_password 插件加载失败，把 MySQL 8 的 lib 目录放到 PATH 最前面
cd release
$env:Path = "C:\Program Files\MySQL\MySQL Server 8.0\lib;" + $env:Path
.\DesignCoreTests.exe
```

- 编译环境：Qt 5.14.2（core / network / sql）、MinGW 7.3 64bit、C++11。
- `tests/main.cpp` 中仓储测试默认连接 `127.0.0.1:3306`、用户 `root`、密码 `123456`、库 `clouddrive_demo`（测试会自动建库、删表重建，**不要指向正式库**）。
- 可用环境变量覆盖连接参数：`DESIGNCORE_MYSQL_HOST`、`DESIGNCORE_MYSQL_PORT`、`DESIGNCORE_MYSQL_USER`、`DESIGNCORE_MYSQL_PWD`、`DESIGNCORE_MYSQL_DB`。
- 仓储层的事务封装：优先使用 `QSqlDatabase::transaction()/commit()/rollback()`；若运行环境的 QMYSQL 驱动未声明 `Transactions` 特性，则退化为直接执行 `START TRANSACTION / COMMIT / ROLLBACK` 语句（本机实测走了这条路径，300 项断言全部通过）。

## 边界说明

- 本目录是**机制验证代码**，不包含 TLS 证书部署、多节点会话路由、真实压测脚本等需要部署环境的内容（对应文档 17 章能力边界与 14 章压测要求，标注为“待确认”）。
- 示例未实现文件删除 / 引用计数 / Blob GC，与文档 A.17 描述的项目边界保持一致。
- 原 QtIM 的 `Client/`、`Server/` 仍保持原有实现（位图断点续传、心跳重连、同内容共享等），本目录用于对照面试文档中更完整的设计方案。