#ifndef FILE_H
#define FILE_H

#include <QListWidget>
#include <QWidget>

#include "protocol.h"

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
    void uploadFileData();


    QString m_strUserPath;
    QString m_strCurPath;
    QList<FileInfo*> m_pFileInfoList;
    QString m_strFileLocalPath;



private slots:
    void uploadFileErrorBox(const QString& msg);

    void on_mkdir_PB_clicked();

    void on_flush_PB_clicked();

    void on_del_PB_clicked();

    void on_rename_PB_clicked();

    void on_listWidget_itemDoubleClicked(QListWidgetItem *item);

    void on_return_PB_clicked();

    void on_move_PB_clicked();

    void on_upload_PB_clicked();

private:
    Ui::File *ui;
};

#endif // FILE_H
