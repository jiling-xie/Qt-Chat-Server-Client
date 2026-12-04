#include "client.h"
#include "file.h"
#include "ui_file.h"
#include "uploadtask.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMessageBox>
#include <QProgressDialog>
#include <QDebug>

namespace {

/* caName 是 32 字节定长，可能没有结束符，按实际长度取 */
QString nameOf(const FileInfo* info)
{
    int n = 0;
    while(n < NAME_LEN && info->caName[n] != '\0') ++n;
    return QString::fromUtf8(info->caName, n);
}

} // namespace

File::File(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::File)
{
    ui->setupUi(this);

    m_strUserPath = QString("%1/%2").arg(Client::getInstance().m_rootPath)
                                    .arg(Client::getInstance().m_strLoginName);
    m_strCurPath = m_strUserPath;
    flushFile();
}

File::~File()
{
    qDeleteAll(m_pFileInfoList);
    m_pFileInfoList.clear();
    delete ui;
}

void File::flushFile()
{
    const QByteArray path = m_strCurPath.toUtf8();
    PDU* pdu = mkPDU(uint(path.size() + 1));
    memcpy(pdu->caMsg, path.constData(), size_t(path.size()));
    pdu->uiType = ENUM_TYPE_FLUSH_FILE_REQUEST;
    Client::getInstance().sendMsg(pdu);
}

void File::updateFileList(QList<FileInfo *> pFileInfoList)
{
    // 上一次的 FileInfo 在这里释放，避免反复刷新造成泄漏
    qDeleteAll(m_pFileInfoList);
    m_pFileInfoList = pFileInfoList;

    ui->listWidget->clear();
    for(FileInfo* fileInfo : pFileInfoList){
        QListWidgetItem* item = new QListWidgetItem;
        const QString name = nameOf(fileInfo);
        item->setText(name);
        item->setToolTip(name);
        item->setIcon(QIcon(fileInfo->iFileType == 0 ? ":/folder.png" : ":/file.png"));
        ui->listWidget->addItem(item);
    }
}

/* ---------------------------- 上传 ---------------------------- */

void File::on_upload_PB_clicked()
{
    const QString path = QFileDialog::getOpenFileName();
    if(path.isEmpty()) return;

    QFileInfo info(path);
    if(!info.exists() || !info.isFile()){
        QMessageBox::information(this, "提示", "文件不存在");
        return;
    }
    if(info.size() <= 0){
        QMessageBox::information(this, "提示", "不支持上传空文件");
        return;
    }
    if(info.size() > 8LL * 1024 * 1024 * 1024){
        QMessageBox::information(this, "提示", "单个文件暂不支持超过 8GB");
        return;
    }
    if(Client::getInstance().m_uploadTask != nullptr &&
       Client::getInstance().m_uploadTask->isActive()){
        QMessageBox::information(this, "提示", "已有上传任务在进行中，请等待完成");
        return;
    }

    m_strFileLocalPath = path;

    UploadTask* task = new UploadTask(path, m_strCurPath);
    Client::getInstance().m_uploadTask = task;

    connect(task, &UploadTask::progressChanged, this, &File::onUploadProgress);
    connect(task, &UploadTask::finished, this, &File::onUploadFinished);
    connect(task, &UploadTask::failed, this, &File::onUploadFailed);

    m_progress = new QProgressDialog("正在计算文件指纹…", "取消", 0, 100, this);
    m_progress->setWindowTitle("上传");
    m_progress->setWindowModality(Qt::WindowModal);
    m_progress->setAutoClose(false);
    m_progress->setAutoReset(false);
    m_progress->setMinimumDuration(0);
    connect(m_progress, &QProgressDialog::canceled, this, [this](){
        if(Client::getInstance().m_uploadTask != nullptr){
            Client::getInstance().m_uploadTask->cancel();
        }
    });
    m_progress->show();

    task->start();
}

void File::onUploadProgress(int percent, qint64 done, qint64 total)
{
    if(m_progress == nullptr) return;
    m_progress->setValue(percent);
    m_progress->setLabelText(QString("正在上传 %1\n%2 / %3（%4%）")
                             .arg(QFileInfo(m_strFileLocalPath).fileName())
                             .arg(done / 1024 / 1024)
                             .arg(total / 1024 / 1024)
                             .arg(percent));
}

void File::onUploadFinished(const QString& msg)
{
    resetUploadTask();
    QMessageBox::information(this, "上传完成", msg);
    flushFile();
}

void File::onUploadFailed(const QString& msg)
{
    resetUploadTask();
    QMessageBox::warning(this, "上传失败", msg);
    flushFile();
}

void File::resetUploadTask()
{
    if(m_progress != nullptr){
        m_progress->close();
        m_progress->deleteLater();
        m_progress = nullptr;
    }

    if(Client::getInstance().m_uploadTask != nullptr){
        Client::getInstance().m_uploadTask->deleteLater();
        Client::getInstance().m_uploadTask = nullptr;
    }
}

void File::uploadFileErrorBox(const QString &msg)
{
    QMessageBox::information(this, "提示", msg);
}

/* ---------------------------- 目录/文件操作 ---------------------------- */

void File::on_mkdir_PB_clicked()
{
    const QString name = QInputDialog::getText(this, "提示", "请输入文件夹名:");
    if(name.isEmpty()) return;
    if(name.toUtf8().size() > NAME_LEN){
        QMessageBox::information(this, "提示", "文件夹名过长（最多 32 字节）");
        return;
    }

    const QByteArray path = m_strCurPath.toUtf8();
    const QByteArray nameUtf8 = name.toUtf8();
    PDU* pdu = mkPDU(uint(path.size() + 1));
    memcpy(pdu->caData, nameUtf8.constData(), size_t(nameUtf8.size()));
    memcpy(pdu->caMsg, path.constData(), size_t(path.size()));
    pdu->uiType = ENUM_TYPE_MKDIR_REQUEST;
    Client::getInstance().sendMsg(pdu);
}

void File::on_flush_PB_clicked()
{
    flushFile();
}

void File::on_del_PB_clicked()
{
    QListWidgetItem* item = ui->listWidget->currentItem();
    if(item == nullptr) return;

    const int ret = QMessageBox::question(this, "删除",
                                          QString("确认删除「%1」吗？").arg(item->text()));
    if(ret != QMessageBox::Yes) return;

    const QString path = QString("%1/%2").arg(m_strCurPath).arg(item->text());
    const QByteArray pathUtf8 = path.toUtf8();
    PDU* pdu = mkPDU(uint(pathUtf8.size() + 1));
    pdu->uiType = ENUM_TYPE_DEL_FILE_REQUEST;
    memcpy(pdu->caMsg, pathUtf8.constData(), size_t(pathUtf8.size()));
    Client::getInstance().sendMsg(pdu);
}

void File::on_rename_PB_clicked()
{
    QListWidgetItem* item = ui->listWidget->currentItem();
    if(item == nullptr) return;

    const QString newName = QInputDialog::getText(this, "重命名", "请输入新文件名");
    if(newName.isEmpty() || newName == item->text()) return;
    if(newName.toUtf8().size() > NAME_LEN){
        QMessageBox::information(this, "提示", "文件名过长（最多 32 字节）");
        return;
    }

    const QByteArray path = m_strCurPath.toUtf8();
    const QByteArray oldName = item->text().toUtf8();
    const QByteArray newNameUtf8 = newName.toUtf8();

    PDU* pdu = mkPDU(uint(path.size() + 1));
    memcpy(pdu->caData, oldName.constData(), size_t(oldName.size()));
    memcpy(pdu->caData + NAME_LEN, newNameUtf8.constData(), size_t(newNameUtf8.size()));
    memcpy(pdu->caMsg, path.constData(), size_t(path.size()));
    pdu->uiType = ENUM_TYPE_RENAME_REQUEST;
    Client::getInstance().sendMsg(pdu);
}

void File::on_move_PB_clicked()
{
    QListWidgetItem* item = ui->listWidget->currentItem();
    if(item == nullptr) return;

    const QString target = QInputDialog::getText(this, "移动", "请输入目标目录（相对当前目录，/ 开头为根目录）");
    if(target.isEmpty()) return;

    const QByteArray path = m_strCurPath.toUtf8();
    const QByteArray nameUtf8 = item->text().toUtf8();
    const QByteArray targetUtf8 = target.toUtf8();

    PDU* pdu = mkPDU(uint(path.size() + 1));
    memcpy(pdu->caData, nameUtf8.constData(), size_t(nameUtf8.size()));
    memcpy(pdu->caData + NAME_LEN, targetUtf8.constData(), size_t(qMin(targetUtf8.size(), NAME_LEN)));
    memcpy(pdu->caMsg, path.constData(), size_t(path.size()));
    pdu->uiType = ENUM_TYPE_MOVE_REQUEST;
    Client::getInstance().sendMsg(pdu);
}

void File::on_listWidget_itemDoubleClicked(QListWidgetItem *item)
{
    for(FileInfo* info : m_pFileInfoList){
        if(nameOf(info) == item->text()){
            if(info->iFileType == 1) return;         // 文件不进入
            m_strCurPath = QString("%1/%2").arg(m_strCurPath).arg(item->text());
            flushFile();
            return;
        }
    }
}

void File::on_return_PB_clicked()
{
    if(m_strCurPath == m_strUserPath) return;
    const int index = m_strCurPath.lastIndexOf('/');
    if(index <= 0) return;
    m_strCurPath.remove(index, m_strCurPath.size() - index);
    flushFile();
}
