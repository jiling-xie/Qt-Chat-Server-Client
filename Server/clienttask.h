#ifndef CLIENTTASK_H
#define CLIENTTASK_H

#include <QRunnable>

class MyTcpSocket;

class CLientTask : public QRunnable
{
public:
    CLientTask(MyTcpSocket *socket);
    void run() override;

private:
    MyTcpSocket *m_socket;
};

#endif // CLIENTTASK_H