#include "framecodec.h"

namespace designcore {

/* ------------------------------ BinaryWriter ------------------------------ */

void BinaryWriter::writeU8(quint8 v)
{
    m_buf.append(char(v));
}

void BinaryWriter::writeU16(quint16 v)
{
    m_buf.append(char((v >> 8) & 0xFF));
    m_buf.append(char(v & 0xFF));
}

void BinaryWriter::writeU32(quint32 v)
{
    m_buf.append(char((v >> 24) & 0xFF));
    m_buf.append(char((v >> 16) & 0xFF));
    m_buf.append(char((v >> 8) & 0xFF));
    m_buf.append(char(v & 0xFF));
}

void BinaryWriter::writeU64(quint64 v)
{
    for (int shift = 56; shift >= 0; shift -= 8) {
        m_buf.append(char((v >> shift) & 0xFF));
    }
}

void BinaryWriter::writeBytes(const QByteArray &bytes)
{
    m_buf.append(bytes);
}

/* ------------------------------ BinaryReader ------------------------------ */

BinaryReader::BinaryReader(const QByteArray &data)
    : m_data(data)
{
}

bool BinaryReader::require(int n)
{
    if (!m_ok) return false;
    if (n < 0 || m_pos + n > m_data.size()) {
        m_ok = false;
        return false;
    }
    return true;
}

bool BinaryReader::readU8(quint8 &out)
{
    if (!require(1)) return false;
    out = quint8(m_data.at(m_pos));
    m_pos += 1;
    return true;
}

bool BinaryReader::readU16(quint16 &out)
{
    if (!require(2)) return false;
    out = quint16((quint8(m_data.at(m_pos)) << 8) | quint8(m_data.at(m_pos + 1)));
    m_pos += 2;
    return true;
}

bool BinaryReader::readU32(quint32 &out)
{
    if (!require(4)) return false;
    out = (quint32(quint8(m_data.at(m_pos))) << 24)
        | (quint32(quint8(m_data.at(m_pos + 1))) << 16)
        | (quint32(quint8(m_data.at(m_pos + 2))) << 8)
        | quint32(quint8(m_data.at(m_pos + 3)));
    m_pos += 4;
    return true;
}

bool BinaryReader::readU64(quint64 &out)
{
    if (!require(8)) return false;
    quint64 v = 0;
    for (int i = 0; i < 8; ++i) {
        v = (v << 8) | quint64(quint8(m_data.at(m_pos + i)));
    }
    out = v;
    m_pos += 8;
    return true;
}

bool BinaryReader::readBytes(int len, QByteArray &out)
{
    if (len < 0 || !require(len)) return false;
    out = m_data.mid(m_pos, len);
    m_pos += len;
    return true;
}

/* -------------------------------- FrameCodec ------------------------------- */

QByteArray FrameCodec::encode(const Frame &frame, QString *error)
{
    if (frame.flags != 0) {
        if (error) *error = QStringLiteral("flags 在 V1 必须为 0");
        return QByteArray();
    }
    if (frame.payload.size() > int(kDefaultMaxPayload)) {
        if (error) *error = QStringLiteral("payload 超过最大帧上限");
        return QByteArray();
    }

    BinaryWriter w;
    w.writeU32(kFrameMagic);
    w.writeU16(kFrameVersion);
    w.writeU16(frame.type);
    w.writeU16(frame.flags);
    w.writeU16(quint16(kFrameHeaderSize));
    w.writeU32(quint32(frame.payload.size()));
    w.writeU64(frame.requestId);
    w.writeBytes(frame.payload);
    return w.data();
}

/* ------------------------------- FrameDecoder ------------------------------ */

FrameDecoder::FrameDecoder(quint32 maxPayload)
    : m_maxPayload(maxPayload)
{
}

void FrameDecoder::feed(const QByteArray &bytes)
{
    m_buffer.append(bytes);
}

void FrameDecoder::reset()
{
    m_buffer.clear();
}

FrameDecoder::Result FrameDecoder::next(Frame &out, QString *error)
{
    if (m_buffer.size() < kFrameHeaderSize) {
        return NeedMore;
    }

    BinaryReader r(m_buffer);
    quint32 magic = 0;
    quint16 version = 0, type = 0, flags = 0, headerSize = 0;
    quint32 payloadSize = 0;
    quint64 requestId = 0;
    r.readU32(magic);
    r.readU16(version);
    r.readU16(type);
    r.readU16(flags);
    r.readU16(headerSize);
    r.readU32(payloadSize);
    r.readU64(requestId);

    QString reason;
    if (magic != kFrameMagic) {
        reason = QStringLiteral("magic 不匹配");
    } else if (version != kFrameVersion) {
        reason = QStringLiteral("版本不支持");
    } else if (headerSize != quint16(kFrameHeaderSize)) {
        reason = QStringLiteral("headerSize 不一致");
    } else if (flags != 0) {
        reason = QStringLiteral("flags 非 0");
    } else if (payloadSize > m_maxPayload) {
        reason = QStringLiteral("payloadSize 超过上限");
    }

    if (!reason.isEmpty()) {
        // 不可信的长度字段：直接丢弃缓冲，不能按它去分配内存或等待无限数据
        m_buffer.clear();
        if (error) *error = reason;
        return Error;
    }

    if (quint64(m_buffer.size()) < quint64(kFrameHeaderSize) + quint64(payloadSize)) {
        return NeedMore; // 半包，等下一次 feed
    }

    out.type = type;
    out.flags = flags;
    out.requestId = requestId;
    out.payload = m_buffer.mid(kFrameHeaderSize, int(payloadSize));
    m_buffer.remove(0, kFrameHeaderSize + int(payloadSize));
    return FrameReady;
}

} // namespace designcore