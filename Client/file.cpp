#include "client.h"
#include "file.h"
#include "ui_file.h"
#include "uploader.h"

#include <QFileDialog>
#include <QMessageBox>
#include <qinputdialog.h>

File::File(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::File)
{
    ui->setupUi(this);
    m_strUserPath=QString("%1/%2").arg(Client::getInstance().m_rootPath).arg(Client::getInstance().m_strLoginName);
    m_strCurPath=m_strUserPath;
    flushFile();
}

File::~File()
{
    delete ui;
}

void File::flushFile()
{
    PDU* pdu=mkPDU(m_strCurPath.toStdString().size()+1);
    memcpy(pdu->caMsg,m_strCurPath.toStdString().c_str(),m_strCurPath.toStdString().size());
    pdu->uiType=ENUM_TYPE_FLUSH_FILE_REQUEST;
    Client::getInstance().sendMsg(pdu);
}

void File::updateFileList(QList<FileInfo *> pFileInfoList)
{
    foreach(FileInfo* fileInfo,m_pFileInfoList){//在下一次刷新文件列表之前 m_pFileInfo都会被使用,因此下一次调用函数时释放m_pFileInfo
        delete fileInfo;
    }
    m_pFileInfoList.clear();
    m_pFileInfoList=pFileInfoList;//存储文件信息 方便后续知道文件类型
    ui->listWidget->clear();
    foreach(FileInfo* fileInfo,pFileInfoList){
        QListWidgetItem* pItem=new QListWidgetItem;
        if(fileInfo->iFileType==0) pItem->setIcon(QIcon(QPixmap(":/folder.png")));
        else pItem->setIcon(QIcon(QPixmap(":/file.png")));
        pItem->setText(fileInfo->caName);
        ui->listWidget->addItem(pItem);
    }
}

void File::uploadFileData()
{
    Uploader* uploader = new Uploader(m_strFileLocalPath);
    connect(uploader,&Uploader::errorMsg,this,&File::uploadFileErrorBox,Qt::QueuedConnection);
    connect(uploader,&Uploader::uploadPDU,&Client::getInstance(),&Client::sendMsg,Qt::QueuedConnection);
    uploader->start();
}

void File::uploadFileErrorBox(const QString &msg)
{
    QMessageBox::information(this,"提示",msg);
}


void File::on_mkdir_PB_clicked()
{
    QString strName = QInputDialog::getText(this,"提示","请输入文件夹名:");
    if(strName.toStdString().size()>32 || strName.toStdString().size()<=0){
        QMessageBox::information(this,"提示","文件夹名长度不合法");
        return;
    }
    PDU* pdu=mkPDU(m_strCurPath.toStdString().size()+1);
    memcpy(pdu->caMsg,m_strCurPath.toStdString().c_str(),m_strCurPath.toStdString().size());
    memcpy(pdu->caData,strName.toStdString().c_str(),32);
    pdu->uiType=ENUM_TYPE_MKDIR_REQUEST;
    Client::getInstance().sendMsg(pdu);
}

void File::on_flush_PB_clicked()
{
    flushFile();
}

void File::on_del_PB_clicked()
{
    QListWidgetItem* pItem = ui->listWidget->currentItem();
    if(pItem==nullptr) return;
    int ret = QMessageBox::question(this,"删除文件",QString("确认删除文件%1吗?").arg(pItem->text()));
    if(ret != QMessageBox::Yes) return;
    QString strDelFilePath=QString("%1/%2").arg(m_strCurPath).arg(pItem->text());
    qDebug()<<"on_del_PB_clicked strDelFilePath"<<strDelFilePath;
    PDU* pdu=mkPDU(strDelFilePath.toStdString().size());
    pdu->uiType=ENUM_TYPE_DEL_FILE_REQUEST;
    memcpy(pdu->caMsg,strDelFilePath.toStdString().c_str(),strDelFilePath.toStdString().size());
    Client::getInstance().sendMsg(pdu);
}

void File::on_rename_PB_clicked()
{
    QListWidgetItem* pItem = ui->listWidget->currentItem();
    if(pItem == nullptr) return;
    QString strNewName = QInputDialog::getText(this,"重命名","请输入新文件名");
    PDU* pdu = mkPDU(m_strCurPath.toStdString().size());
    memcpy(pdu->caData,pItem->text().toStdString().c_str(),32);
    memcpy(pdu->caData+32,strNewName.toStdString().c_str(),32);
    memcpy(pdu->caMsg,m_strCurPath.toStdString().c_str(),m_strCurPath.toStdString().size());
    pdu->uiType = ENUM_TYPE_RENAME_REQUEST;
    Client::getInstance().sendMsg(pdu);
}

void File::on_listWidget_itemDoubleClicked(QListWidgetItem *item)
{
    for(int i=0;i<m_pFileInfoList.size();i++){
        if(m_pFileInfoList[i]->caName == item->text() && m_pFileInfoList[i]->iFileType == 1){
            return;
        }
        else if(m_pFileInfoList[i]->caName == item->text()){
            m_strCurPath=QString("%1/%2").arg(m_strCurPath).arg(item->text());
            flushFile();
            break;
        }
    }
}

void File::on_return_PB_clicked()
{
    if(m_strCurPath == m_strUserPath) return;
    int index = m_strCurPath.lastIndexOf('/');
    m_strCurPath.remove(index,m_strCurPath.size()-index);
    flushFile();
}

void File::on_move_PB_clicked()
{
    QListWidgetItem* pItem = ui->listWidget->currentItem();
    if(pItem == nullptr) return;
    QString strNewName = QInputDialog::getText(this,"移动","请输入绝对路径路径(/为根目录)");
    if(strNewName.isEmpty()) return;
    PDU* pdu = mkPDU(m_strCurPath.toStdString().size()+1);
    memcpy(pdu->caData,pItem->text().toStdString().c_str(),32);
    memcpy(pdu->caData+32,strNewName.toStdString().c_str(),32);
    memcpy(pdu->caMsg,m_strCurPath.toStdString().c_str(),m_strCurPath.toStdString().size());
    pdu->uiType = ENUM_TYPE_MOVE_REQUEST;
    Client::getInstance().sendMsg(pdu);
}

void File::on_upload_PB_clicked()
{
    m_strFileLocalPath = QFileDialog::getOpenFileName();//路径作为成员变量存储 后续才开始上传 目前只是初始化
    qDebug()<<"m_strFileLocalPath"<<m_strFileLocalPath;
    if(m_strFileLocalPath.isEmpty()) return;
    QFile file(m_strFileLocalPath);
    qint64 iFileSize = file.size();
    int index = m_strFileLocalPath.lastIndexOf('/');
    QString fileName = m_strFileLocalPath.right(m_strFileLocalPath.size()-index-1);
    qDebug()<<"fileName"<<fileName;
    PDU* pdu = mkPDU(m_strCurPath.toStdString().size()+1);
    memcpy(pdu->caData,fileName.toStdString().c_str(),32);
    memcpy(pdu->caData+32,&iFileSize,sizeof(qint64));
    memcpy(pdu->caMsg,m_strCurPath.toStdString().c_str(),m_strCurPath.toStdString().size());
    pdu->uiType = ENUM_TYPE_UPLOAD_FILE_INIT_REQUEST;
    Client::getInstance().sendMsg(pdu);
}
