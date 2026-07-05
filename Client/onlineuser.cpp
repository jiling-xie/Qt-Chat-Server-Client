#include "client.h"
#include "onlineuser.h"
#include "ui_onlineuser.h"
#include <QListWidget>

OnlineUser::OnlineUser(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::OnlineUser)
{
    ui->setupUi(this);
}

OnlineUser::~OnlineUser()
{
    delete ui;
}

void OnlineUser::updateLW(const QStringList &userList)
{
    ui->listWidget->clear();//先清除一下,避免已有的重复添加
    ui->listWidget->addItems(userList);//添加
}

void OnlineUser::on_listWidget_itemDoubleClicked(QListWidgetItem *item)
{
    QString strCurName = Client::getInstance().m_strLoginName;
    QString strTarName = item->text();
    PDU* pdu=mkPDU();
    memcpy(pdu->caData,strCurName.toStdString().c_str(),32);
    memcpy(pdu->caData+32,strTarName.toStdString().c_str(),32);
    qDebug()<<"pdu->caData"<<pdu->caData;
    pdu->uiType=ENUM_TYPE_ADD_FRIEND_REQUEST;
    Client::getInstance().sendMsg(pdu);
}
