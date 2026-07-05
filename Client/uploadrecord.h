#ifndef UPLOADRECORD_H
#define UPLOADRECORD_H

#include <QString>
#include <QSettings>
#include <QFileInfo>

class UploadRecord
{
public:
    // 获取已上传字节数
    static qint64 getOffset(const QString& filePath)
    {
        QSettings settings("upload.ini", QSettings::IniFormat);
        QString key = getKey(filePath);
        return settings.value(key, 0).toLongLong();
    }

    // 保存已上传字节数
    static void setOffset(const QString& filePath, qint64 offset)
    {
        QSettings settings("upload.ini", QSettings::IniFormat);
        settings.setValue(getKey(filePath), offset);
    }

    // 删除记录（上传完成后调用）
    static void remove(const QString& filePath)
    {
        QSettings settings("upload.ini", QSettings::IniFormat);
        settings.remove(getKey(filePath));
    }

private:
    static QString getKey(const QString& filePath)
    {
        QFileInfo info(filePath);
        // 用文件名+大小作为key
        return info.fileName() + "_" + QString::number(info.size());
    }
};

#endif
