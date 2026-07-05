#ifndef CLIENT_H
#define CLIENT_H

#include "reshandle.h"
#include "protocol.h"

#include <QTcpSocket>
#include <QWidget>

QT_BEGIN_NAMESPACE
namespace Ui { class Client; }
QT_END_NAMESPACE

class Client : public QWidget
{
    Q_OBJECT

public:
    QString m_strIP;
    quint16 m_usPort;
    QTcpSocket m_socket;//实例化QTcpSocket对象
    QString m_strLoginName;
    ResHandle* m_handle_msg;
    QString m_rootPath;
    QByteArray buff;


    ~Client();
    void loadConfig();//加载配置文件
    static Client& getInstance();//全局访问节点

    PDU* readMsg();
    void handleMsg(PDU* pdu);


public slots:
    void showConnect();//槽函数声明
    void sendMsg(PDU* pdu);//封装发送消息的函数
    void receiveMsg();



private slots:
//    void on_pushButton_clicked();
    void on_login_PB_clicked();//登录槽函数
    void on_regist_PB_clicked();//注册槽函数


private://私有构造函数 删除拷贝构造和赋值运算符 防止创建新对象来实现单例
    Client(QWidget *parent = nullptr);
    Client(const Client& instance) = delete;
    Client& operator=(const Client&)=delete;
    Ui::Client *ui;
};
#endif // CLIENT_H
