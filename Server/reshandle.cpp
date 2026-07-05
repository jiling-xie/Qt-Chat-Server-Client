#include "reshandle.h"
#include "mytcpserver.h"
#include "operatedb.h"
#include "server.h"
#include <QDebug>
#include <QDir>

ResHandle::ResHandle()
{

}

PDU *ResHandle::handle_regist()
{
    //取出用户名 密码
    char caName[32]={'\0'};
    char caPwd[32]={'\0'};
    memcpy(caName,pdu->caData,32);
    memcpy(caPwd,pdu->caData+32,32);
    qDebug() <<"caName"<<caName<<"caPwd"<<caPwd;
    //调用handleRegist函数处理注册并用ret接收返回值
    bool ret = OperateDB::getInstance().handleRegist(caName,caPwd);
    if(ret){//注册成功创建文件夹
        QDir dir;
        bool res = dir.mkdir(QString("%1/%2").arg(Server::getInstance().m_rootPath).arg(caName));
        qDebug()<<"创建"<<caName<<"用户文件夹 res"<<res;
    }
    qDebug() <<"regist ret"<<ret;
    //将注册是否成功返回给客户端
    PDU* respdu=mkPDU();
    memcpy(respdu->caData,&ret,sizeof(bool));
    respdu->uiType=ENUM_TYPE_REGIST_REPOND;
    return respdu;
}

PDU *ResHandle::handle_find()
{
    char caName[32];
    memcpy(caName,pdu->caData,32);
    qDebug() <<"caName"<<caName;
    int ret = OperateDB::getInstance().handleFindUser(caName);
    qDebug() <<"handleFindUser ret:"<<ret;
    PDU* respdu = mkPDU();
    memcpy(respdu->caData,&ret,sizeof (int));
    respdu->uiType=ENUM_TYPE_FIND_USER_REPOND;
    return respdu;
}

PDU *ResHandle::handle_login(QString& m_strLoginName)
{
    if (pdu == nullptr) {
           qDebug() << "handle_login error: pdu is null";
           return nullptr;
       }
    char caName[32]={'\0'};
    memcpy(caName,pdu->caData,32);
    char caPwd[32]={'\0'};
    memcpy(caPwd,pdu->caData+32,32);
    qDebug() <<"caName"<<caName<<"caPwd"<<caPwd;
    bool ret = OperateDB::getInstance().handleLogin(caName,caPwd);
    if(ret) m_strLoginName=caName ;//如果登录成功 记录登录用户名
    qDebug() <<"handleLogin ret:"<<ret;
    PDU* respdu = mkPDU();
    memcpy(respdu->caData,&ret,sizeof (bool));
    respdu->uiType=ENUM_TYPE_LOGIN_REPOND;
    return respdu;
}

PDU *ResHandle::handle_onlinUser()
{
    QStringList resList=OperateDB::getInstance().handleOnlineUser();
    PDU* respdu=mkPDU(resList.size()*32);
    for(int i=0;i<resList.size();i++){
        memcpy(respdu->caMsg+i*32,resList[i].toStdString().c_str(),32);
    }
    respdu->uiType=ENUM_TYPE_ONLINE_USER_REPOND;
    return respdu;
}

PDU *ResHandle::handle_addFriend()
{
    char caCurName[32]={'\0'};
    char caTarName[32]={'\0'};
    memcpy(caCurName,pdu->caData,32);
    memcpy(caTarName,pdu->caData+32,32);
    //判断调用数据库处理函数是否满足加好友的条件
    int ret=OperateDB::getInstance().handleAddFriend(caCurName,caTarName);
    qDebug() <<"ret"<<ret;
    if(ret==1){
        //服务器调用转发函数转发给目标客户端
        pdu->uiType=ENUM_TYPE_ADD_FRIEND_FORWARD;
        MyTcpServer::getInstance().forward(pdu,caTarName);
        return nullptr;
    }
    PDU* respdu=mkPDU();
    respdu->uiType=ENUM_TYPE_ADD_FRIEND_REPOND;
    memcpy(respdu->caData,&ret,sizeof(int));
    return respdu;
}

PDU *ResHandle::handle_addFriend_agree()
{
    char caCurName[32]={'\0'};
    char caTarName[32]={'\0'};
    memcpy(caCurName,pdu->caData,32);
    memcpy(caTarName,pdu->caData+32,32);
    bool ret=OperateDB::getInstance().handleAddFriendAgree(caCurName,caTarName);
    qDebug() <<"handle_addFriend_agree  ret:"<<ret;
    PDU* respdu=mkPDU();
    respdu->uiType=ENUM_TYPE_ADD_FRIEND_AGREE_REPOND;
    memcpy(respdu->caData,&ret,sizeof (bool));
    MyTcpServer::getInstance().forward(respdu,caCurName);
    return respdu;
}

PDU *ResHandle::handle_flushFriend()
{
    QStringList res = OperateDB::getInstance().handleFlushFriend(pdu->caData);
    PDU* respdu=mkPDU(res.size()*32);
    respdu->uiType=ENUM_TYPE_FLUSH_FRIEND_REPOND;
    for(int i=0;i<res.size();i++){
        memcpy(respdu->caMsg+i*32,res[i].toStdString().c_str(),32);
    }
    qDebug()<<"handle_flushFriend pdu->caMsg"<<pdu->caMsg;
    return respdu;
}

PDU *ResHandle::handle_deleteFriend()
{
    char caCurName[32]={'\0'};
    char caTarName[32]={'\0'};
    memcpy(caCurName,pdu->caData,32);
    memcpy(caTarName,pdu->caData+32,32);
    bool ret = OperateDB::getInstance().handleDeleteFriend(caCurName,caTarName);
    PDU* respdu=mkPDU();
    respdu->uiType=ENUM_TYPE_DELETE_FRIEND_REPOND;
    memcpy(respdu->caData,&ret,sizeof (bool));
    return respdu;
}

PDU *ResHandle::handle_chat()
{
    qDebug()<<"服务器处理聊天请求";
    char caTarName[32]={'\0'};
    memcpy(caTarName,pdu->caData+32,32);
    pdu->uiType=ENUM_TYPE_CHAT_FORWARD;
    MyTcpServer::getInstance().forward(pdu,caTarName);
    return NULL;
    qDebug()<<"服务器处理聊天请求结束";
}

PDU *ResHandle::handle_mkdir()
{
    QString strPath=QString("%1/%2").arg(pdu->caMsg).arg(pdu->caData);
    qDebug()<<"handle_Mkdir strPath"<<strPath;
    QDir dir;
    bool ret = dir.mkdir(strPath);
    PDU* respdu=mkPDU();
    memcpy(respdu->caData,&ret,sizeof (bool));
    respdu->uiType=ENUM_TYPE_MKDIR_REPOND;
    return respdu;
}
PDU *ResHandle::handle_flushFile()
{
    qDebug()<<"进入处理刷新文件列表函数";
    QDir dir(pdu->caMsg);
    QFileInfoList fileInfoList = dir.entryInfoList();
    //统计有效文件
    int ivoidCount=0;
    for(auto & fileinfo:fileInfoList){
        if(fileinfo.fileName()!="." && fileinfo.fileName()!="..") ivoidCount++;
    }

    PDU* respdu=mkPDU(ivoidCount * sizeof(FileInfo));
    respdu->uiType=ENUM_TYPE_FLUSH_FILE_REPOND;
    for(int i=0, j=0; i<fileInfoList.size();i++){
        if(fileInfoList[i].fileName() == "." || fileInfoList[i].fileName() == "..") continue;
        FileInfo* pFileInfo = (FileInfo*)(respdu->caMsg+j++ * sizeof(FileInfo));
        if(fileInfoList[i].isDir()) pFileInfo->iFileType=0;//文件夹类型
        else pFileInfo->iFileType=1;//文件类型
        memcpy(pFileInfo->caName,fileInfoList[i].fileName().toStdString().c_str(),32);
        qDebug()<<"handle_flushFile pFileInfo->caName"<<pFileInfo->caName;
    }
    for(int i = 0; i < ivoidCount; ++i) {
        FileInfo* info = (FileInfo*)(respdu->caMsg + i * sizeof(FileInfo));
        qDebug() << "File" << i << "Name:" << info->caName << "Type:" << info->iFileType;
    }
    return respdu;
}

PDU *ResHandle::handle_delFile()
{
    QFileInfo fileinfo(pdu->caMsg);
    bool ret;
    if(fileinfo.isDir()){
        QDir dir(pdu->caMsg);
        ret = dir.removeRecursively();
    }
    else {
        QFile file;
        ret = file.remove(pdu->caMsg);
    }
    qDebug()<<"handle_delFile ret"<<ret;
    PDU* respdu = mkPDU();
    respdu->uiType=ENUM_TYPE_DEL_FILE_REPOND;
    memcpy(respdu->caData,&ret,sizeof(bool));
    return respdu;
}

PDU *ResHandle::handle_rename()
{
    char caOldName[32]={'\0'};
    char caNewName[32]={'\0'};
    memcpy(caOldName,pdu->caData,32);
    memcpy(caNewName,pdu->caData+32,32);
    QString strOldPath=QString("%1/%2").arg(pdu->caMsg).arg(caOldName);
    QString strNewPath=QString("%1/%2").arg(pdu->caMsg).arg(caNewName);
    QFileInfo fileinfo(strOldPath);
    bool ret;
    if(fileinfo.isDir()){
        QDir dir(strOldPath);
        ret = dir.rename(strOldPath,strNewPath);
    }else {
        QFile file;
        ret = file.rename(strOldPath,strNewPath);
    }
    qDebug()<<"rename ret"<<ret;
    PDU* respdu = mkPDU();
    respdu->uiType=ENUM_TYPE_RENAME_REPOND;
    memcpy(respdu->caData,&ret,sizeof(bool));
    return respdu;
}

PDU *ResHandle::handle_move()
{
    char caOldName[32] = {'\0'};
    char caNewName[32] = {'\0'};
    memcpy(caOldName, pdu->caData, 32);
    memcpy(caNewName, pdu->caData + 32, 32);
    QString curPath = pdu->caMsg;

    QString strOldPath = QString("%1/%2").arg(curPath).arg(caOldName);
    QFileInfo fileinfo(strOldPath);
    if (!fileinfo.exists()) {
        qDebug() << "源文件不存在";
        bool ret = false;
        PDU *respdu = mkPDU(0);
        respdu->uiType = ENUM_TYPE_MOVE_REPOND;
        memcpy(respdu->caData, &ret, sizeof(bool));
        return respdu;
    }

    // 解析目标目录（支持相对/绝对路径）
    QDir curDir(curPath);
    QString targetDir = curDir.absoluteFilePath(caNewName);
    QDir targetDirObj(targetDir);
    if (!targetDirObj.exists()) return nullptr;

    // 最终新路径 = 目标目录 + 原文件名
    QString strNewPath = QString("%1/%2").arg(targetDir).arg(caOldName);

    // 禁止移动到自身
    if (strOldPath == strNewPath) return nullptr;

    bool ret = false;
    if (fileinfo.isDir()) {
        QDir dir;
        ret = dir.rename(strOldPath, strNewPath);
    } else {
        ret = QFile::rename(strOldPath, strNewPath);
    }

    qDebug() << "move result" << ret;
    PDU *respdu = mkPDU(0);
    respdu->uiType = ENUM_TYPE_MOVE_REPOND;
    memcpy(respdu->caData, &ret, sizeof(bool));
    return respdu;
}

PDU *ResHandle::handle_uploadFileInit()
{
    char caFileName[32]={'\0'};
    memcpy(caFileName,pdu->caData,32);
    memcpy(&m_ifileSize,pdu->caData+32,sizeof(qint64));
    m_ireceiveSize=0;
    QString strPath = QString("%1/%2").arg(pdu->caMsg).arg(caFileName);
    m_file.setFileName(strPath);
    bool ret = m_file.open(QIODevice::WriteOnly);
    qDebug() << "handle_uploadFileInit ret" << ret;
    PDU *respdu = mkPDU(0);
    respdu->uiType = ENUM_TYPE_UPLOAD_FILE_INIT_REPOND;
    memcpy(respdu->caData, &ret, sizeof(bool));
    return respdu;
}

PDU *ResHandle::handle_uploadFileData()
{
    m_file.write(pdu->caMsg,pdu->uiMsgLen);
    m_ireceiveSize += pdu->uiMsgLen;
    if(m_ireceiveSize < m_ifileSize){
        return nullptr;
    }
    m_file.close();
    PDU *respdu = mkPDU();
    respdu->uiType = ENUM_TYPE_UPLOAD_FILE_DATA_REPOND;
    return respdu;
}



