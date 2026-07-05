#include "protocol.h"
#include "uploader.h"

#include <QFile>
#include <QMessageBox>
#include <QThread>



Uploader::Uploader(QString m_strFileLocalPath)
{
    this->m_strFileLocalPath=m_strFileLocalPath;
}

void Uploader::start()
{
    QThread* thread = new QThread;//新建一个子线程
    this->moveToThread(thread);//将当前对象移交给线程
    //关联线程开始和上传文件的函数
    connect(thread,&QThread::started,this,&Uploader::uploadFile,Qt::QueuedConnection);
    //关联上传完成和退出线程
    connect(this,&Uploader::finished,thread,&QThread::quit,Qt::QueuedConnection);
    connect(this,&Uploader::finished,thread,&QThread::deleteLater,Qt::QueuedConnection);

//启动子线程。一旦子线程的事件循环开始运行，它会立刻发射 started() 信号，从而触发主线程中的 uploadFile() 函数在子线程中执行。
    thread->start();
}

void Uploader::uploadFile()
{
    QFile file(m_strFileLocalPath);
    if(!file.open(QIODevice::ReadOnly)) {
        emit errorMsg("打开文件失败");
        emit finished();
    }
    //循环分段读取文件内容
    while(1){
        PDU* datapdu = mkPDU(4096);
        datapdu->uiType = ENUM_TYPE_UPLOAD_FILE_DATA_REQUEST;
        qint64 ret = file.read(datapdu->caMsg,4096);
        if(ret == 0){
            break;
        }
        else if(ret < 0){
            emit errorMsg("上传文件失败");
            break;
        }
        //更新一下pdu长度 最后一次读取长度可能不等于4096
        datapdu->uiMsgLen = ret;
        datapdu->uiTotalLen = ret + sizeof(PDU);
        emit uploadPDU(datapdu);
    }
    file.close();
    emit finished();
}
