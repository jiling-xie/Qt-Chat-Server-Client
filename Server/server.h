#ifndef SERVER_H
#define SERVER_H

#include <QWidget>

class Server : public QWidget
{
    Q_OBJECT

public:

    ~Server();
    void loadConfig();//加载配置文件
    static Server& getInstance();
    QString m_strIP;
    quint16 m_usPort;
    QString m_rootPath;
private:
    Server(QWidget *parent = nullptr);
    Server(const Server* instance)=delete;
    Server& operator=(const Server&)=delete;
};
#endif // SERVER_H
