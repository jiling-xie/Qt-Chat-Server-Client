#ifndef DESIGNCORE_FRAMECODEC_H
#define DESIGNCORE_FRAMECODEC_H

#include <QByteArray>
#include <QString>
#include <QtGlobal>

namespace designcore {

/*
 * 显式帧协议（对应设计文档 5.2 / 5.3 / 5.4 / 5.6）：
 *   magic:u32 version:u16 type:u16 flags:u16 headerSize:u16
 *   payloadSize:u32 requestId:u64          -> 固定 24 字节帧头
 *
 * 不直接发送 C++ 结构体内存：字段逐个按网络字节序（大端）写入，
 * 不依赖编译器对齐、padding 或主机字节序。
 */
const quint32 kFrameMagic = 0x43444652u; // "CDFR"
const quint16 kFrameVersion = 1;
const int kFrameHeaderSize = 24;
const quint32 kDefaultMaxPayload = 8 * 1024 * 1024;

struct Frame
{
    quint16 type = 0;        // MessageType，业务消息编号
    quint16 flags = 0;       // 预留扩展，V1 必须为 0
    quint64 requestId = 0;   // 一次请求/响应的关联编号
    QByteArray payload;      // 业务消息体，按 type 解码
};

/* 大端序写入器：写入后的字节就是最终要放进 Frame.payload 的网络字节。 */
class BinaryWriter
{
public:
    void writeU8(quint8 v);
    void writeU16(quint16 v);
    void writeU32(quint32 v);
    void writeU64(quint64 v);
    void writeBytes(const QByteArray &bytes);

    const QByteArray &data() const { return m_buf; }

private:
    QByteArray m_buf;
};

/* 带边界检查的大端序读取器：任何越界读取都会把 ok() 置为 false。 */
class BinaryReader
{
public:
    explicit BinaryReader(const QByteArray &data);

    bool readU8(quint8 &out);
    bool readU16(quint16 &out);
    bool readU32(quint32 &out);
    bool readU64(quint64 &out);
    bool readBytes(int len, QByteArray &out);

    bool ok() const { return m_ok; }
    int remaining() const { return m_data.size() - m_pos; }

private:
    bool require(int n);

    const QByteArray &m_data;
    int m_pos = 0;
    bool m_ok = true;
};

class FrameCodec
{
public:
    /* 编码一个 Frame；flags 非 0 或 payload 超过上限时返回空并写 error。 */
    static QByteArray encode(const Frame &frame, QString *error = nullptr);
};

/*
 * 累积缓冲解码器：TCP 只保证字节顺序，不保证消息边界。
 * 先校验 24 字节帧头，再按 payloadSize 等待完整负载。
 * 任一非法字段（magic/version/headerSize/flags/超大 payloadSize）都会被拒绝。
 */
class FrameDecoder
{
public:
    enum Result { NeedMore, FrameReady, Error };

    explicit FrameDecoder(quint32 maxPayload = kDefaultMaxPayload);

    void feed(const QByteArray &bytes);
    Result next(Frame &out, QString *error = nullptr);
    void reset();
    int bufferedBytes() const { return m_buffer.size(); }

private:
    QByteArray m_buffer;
    quint32 m_maxPayload;
};

} // namespace designcore

#endif // DESIGNCORE_FRAMECODEC_H