#include "server.h"
#include "operatedb.h"
#include <QApplication>
#include <QDebug>

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    OperateDB::getInstance().connectSQL();
    Server::getInstance();
    //w.show();
    return a.exec();
}
