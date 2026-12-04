#ifndef CLIENT_H
#define CLIENT_H

#include "reshandle.h"
#include "protocol.h"

#include <QTcpSocket>
#include <QWidget>
#include <QTimer>

class UploadTask;

namespace Ui {
class Client;
}

class Client : public QWidget
{
    Q_OBJECT

public:
    QString m_strIP;
    quint16 m_usPort = 0;
    QTcpSocket m_socket;
    QString m_strLoginName;
    QString m_strPwd;              // 仅保存在内存，用于断线重连后自动重登
    bool m_bLoggedIn = false;      // 首次登录成功后置位，重连重登时不再重复切界面
    ResHandle* m_handle_msg = nullptr;
    QString m_rootPath;
    QByteArray buff;
    UploadTask* m_uploadTask = nullptr;

    ~Client();
    void loadConfig();
    static Client& getInstance();

    PDU* readMsg();                // 保留接口（实际使用 buff 组包）
    void handleMsg(PDU* pdu);
    void tryRelogin();

public slots:
    void showConnect();
    void sendMsg(PDU* pdu);
    void receiveMsg();
    void onSocketError(QAbstractSocket::SocketError err);
    void onDisconnected();
    void onHeartbeatTimeout();
    void tryReconnect();

private slots:
    void on_login_PB_clicked();
    void on_regist_PB_clicked();

private:
    Client(QWidget *parent = nullptr);
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    Ui::Client *ui;
    QTimer* m_heartbeatTimer = nullptr;
    QTimer* m_reconnectTimer = nullptr;
    int m_missCount = 0;           // 连续未响应的心跳次数
    int m_reconnectDelay = 1000;   // 重连退避：1s -> 2s -> ... -> 30s
};
#endif // CLIENT_H
