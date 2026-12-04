#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <string.h>
#include <stdlib.h>

typedef unsigned int uint;
typedef long long int64;

// 消息类型枚举值 实际上仍然是数字
enum ENUM_TYPE{
    ENUM_TYPE_MIN=0,
    ENUM_TYPE_REGIST_REQUEST,        // 客户端发出注册请求
    ENUM_TYPE_REGIST_REPOND,         // 服务器给出注册响应
    ENUM_TYPE_LOGIN_REQUEST,
    ENUM_TYPE_LOGIN_REPOND,
    ENUM_TYPE_FIND_USER_REQUEST,
    ENUM_TYPE_FIND_USER_REPOND,
    ENUM_TYPE_ONLINE_USER_REQUEST,
    ENUM_TYPE_ONLINE_USER_REPOND,
    ENUM_TYPE_ADD_FRIEND_REQUEST,
    ENUM_TYPE_ADD_FRIEND_REPOND,
    ENUM_TYPE_ADD_FRIEND_FORWARD,
    ENUM_TYPE_ADD_FRIEND_AGREE_REQUEST,
    ENUM_TYPE_ADD_FRIEND_AGREE_REPOND,
    ENUM_TYPE_FLUSH_FRIEND_REQUEST,
    ENUM_TYPE_FLUSH_FRIEND_REPOND,
    ENUM_TYPE_DELETE_FRIEND_REQUEST,
    ENUM_TYPE_DELETE_FRIEND_REPOND,
    ENUM_TYPE_CHAT_REQUEST,
    ENUM_TYPE_CHAT_FORWARD,
    ENUM_TYPE_MKDIR_REQUEST,
    ENUM_TYPE_MKDIR_REPOND,
    ENUM_TYPE_FLUSH_FILE_REQUEST,
    ENUM_TYPE_FLUSH_FILE_REPOND,
    ENUM_TYPE_DEL_FILE_REQUEST,
    ENUM_TYPE_DEL_FILE_REPOND,
    ENUM_TYPE_RENAME_REQUEST,
    ENUM_TYPE_RENAME_REPOND,
    ENUM_TYPE_MOVE_REQUEST,
    ENUM_TYPE_MOVE_REPOND,
    // 心跳保活
    ENUM_TYPE_HEARTBEAT_REQUEST,
    ENUM_TYPE_HEARTBEAT_REPOND,
    // 秒传 / 分片上传 / 共享
    ENUM_TYPE_CHECK_FILE_REQUEST,
    ENUM_TYPE_CHECK_FILE_REPOND,
    ENUM_TYPE_UPLOAD_CHUNK_REQUEST,
    ENUM_TYPE_UPLOAD_CHUNK_REPOND,
    ENUM_TYPE_UPLOAD_DONE_REPOND,
    ENUM_TYPE_UPLOAD_CANCEL_REQUEST,
    ENUM_TYPE_UPLOAD_PROGRESS_FORWARD,
    ENUM_TYPE_UPLOAD_TAKEOVER_FORWARD,
    ENUM_TYPE_MAX=9999,
};

// 心跳参数：25s 一次（NAT 常见 60~120s 超时的一半），连续 3 次无响应判死，服务端 90s 清理
static const int HEARTBEAT_INTERVAL_MS   = 25000;
static const int HEARTBEAT_MAX_MISS      = 3;
static const int HEARTBEAT_TIMEOUT_MS    = 90000;

// 上传参数：4MB 分片、4 路并发、单包上限 8MB
static const int UPLOAD_CHUNK_SIZE       = 4 * 1024 * 1024;
static const int UPLOAD_CONCURRENCY      = 4;
static const int MAX_PACKET_SIZE         = 8 * 1024 * 1024;

// 定长字段
static const int NAME_LEN                = 32;
static const int SHA256_HEX_LEN          = 64;
static const int MAX_PATH_LEN            = 1024;

// CHECK_FILE_REPOND 的结果码
enum CHECK_FILE_RESULT {
    CHECK_RESULT_NEED_UPLOAD = 0,   // 需要上传，按返回的位图补片
    CHECK_RESULT_SECOND      = 1,   // 秒传成功
    CHECK_RESULT_SHARING     = 2,   // 已有用户在上传同一文件，挂为观察者
    CHECK_RESULT_FAILED      = -1   // 失败（路径非法 / 目录不存在等）
};

/*
 * 通信协议
 * caData 与 caMsg 一起组成消息：caData 能存下的消息就存在 caData 中，caMsg 为 0。
 * 所有多字节字段一律用 pduWriteInt/pduWriteInt64 显式拷贝，避免结构体对齐问题。
 */
struct PDU{
    uint uiTotalLen;    // 总长度 = sizeof(PDU) + uiMsgLen
    uint uiMsgLen;      // 柔性数组长度
    uint uiType;        // 消息类型
    char caData[64];    // 参数区
    char caMsg[];       // 实际消息（柔性数组）
};

struct FileInfo{
    char caName[32];
    int iFileType;      // 0 目录 1 文件
};

// 显式读写，避免把不定长缓冲强转成结构体导致的越界/对齐问题
inline void pduWriteInt(char* p, int v)    { memcpy(p, &v, sizeof(int)); }
inline void pduWriteInt64(char* p, int64 v){ memcpy(p, &v, sizeof(int64)); }
inline int  pduReadInt(const char* p)      { int v = 0; memcpy(&v, p, sizeof(int)); return v; }
inline int64 pduReadInt64(const char* p)   { int64 v = 0; memcpy(&v, p, sizeof(int64)); return v; }

/*
 * 各消息的字段布局（偏移单位：字节）
 *
 * HEARTBEAT_REQUEST  caData[0..7]  发送时刻(qint64)
 * HEARTBEAT_REPOND   caData[0..7]  原样回带
 *
 * CHECK_FILE_REQUEST caData[0..63] SHA-256 hex(64)
 *                    caMsg [0..7]  文件大小(qint64)
 *                    caMsg [8..11] 路径长度(int)
 *                    caMsg [12..]  目标文件绝对路径（目录 + 文件名）
 * CHECK_FILE_REPOND  caData[0..3]  result(int)
 *                    caData[4..11] uploadId(qint64)
 *                    caData[12..15]chunkSize(int)
 *                    caData[16..19]totalChunks(int)
 *                    caMsg         位图（每 bit 一片，1=已收到）
 *
 * UPLOAD_CHUNK_REQUEST  caData[0..7] uploadId, [8..11] seq, [12..19] offset
 *                       caMsg       分片数据
 * UPLOAD_CHUNK_REPOND   caData[0..3] seq, [4..7] result
 * UPLOAD_DONE_REPOND    caData[0..3] result
 * UPLOAD_CANCEL_REQUEST caData[0..7] uploadId
 * UPLOAD_PROGRESS_FORWARD caData[0..7] uploadId, [8..11] percent, [12..15] status(0 上传中 1 完成)
 * UPLOAD_TAKEOVER_FORWARD caData[0..7] uploadId, [8..11] chunkSize, [12..15] totalChunks,
 *                         [16..23] 文件大小；caMsg 位图
 */

PDU* mkPDU(uint uiMsgLen=0);   // PDU 初始化函数声明，默认不使用柔性数组

#endif // PROTOCOL_H
