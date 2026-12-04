#ifndef FILE_H
#define FILE_H

#include "protocol.h"

#include <QListWidget>
#include <QWidget>

class QProgressDialog;

namespace Ui {
class File;
}

class File : public QWidget
{
    Q_OBJECT

public:
    explicit File(QWidget *parent = nullptr);
    ~File();

    void flushFile();
    void updateFileList(QList<FileInfo*> pFileInfoList);

    QString m_strUserPath;          // 当前用户的根目录
    QString m_strCurPath;           // 当前浏览目录
    QList<FileInfo*> m_pFileInfoList;
    QString m_strFileLocalPath;

private slots:
    void uploadFileErrorBox(const QString& msg);
    void onUploadProgress(int percent, qint64 done, qint64 total);
    void onUploadFinished(const QString& msg);
    void onUploadFailed(const QString& msg);

    void on_mkdir_PB_clicked();
    void on_flush_PB_clicked();
    void on_del_PB_clicked();
    void on_rename_PB_clicked();
    void on_listWidget_itemDoubleClicked(QListWidgetItem *item);
    void on_return_PB_clicked();
    void on_move_PB_clicked();
    void on_upload_PB_clicked();

private:
    void resetUploadTask();

    Ui::File *ui;
    QProgressDialog* m_progress = nullptr;
};

#endif // FILE_H
