#include "operatedb.h"
#include <QSqlDatabase>
#include <QDebug>
#include <QSqlError>
#include <QSqlQuery>


OperateDB &OperateDB::getInstance()
{
    static OperateDB instance;
    return instance;
}

void OperateDB::connectSQL()
{
    m_db.setHostName("localhost");
    m_db.setPort(3307);
    m_db.setUserName("root");
    m_db.setPassword("123456");
    m_db.setDatabaseName("mydb1011");
    if(m_db.open()) {
        qDebug() <<"数据库连接成功";
    }
    else {
        // 打印完整错误信息（错误类型+文本）
                qDebug() << "数据库连接失败：";
                qDebug() << "错误类型：" << m_db.lastError().type();
                qDebug() << "错误文本：" << m_db.lastError().text();
                qDebug() << "驱动是否可用：" << QSqlDatabase::isDriverAvailable("QMYSQL");
    }
}

OperateDB::~OperateDB()
{
    m_db.close();
}

bool OperateDB::handleRegist(const char *caName, const char *caPwd)
{
    if(caName==NULL || caPwd==NULL) return false;
    QString sql=QString("select * from user_info where name='%1'").arg(caName);//查询用户是否够存在
    QSqlQuery q;
    if(!q.exec(sql) || q.next()){//q.next()有结果则返回true sql执行失败或用户已存在
        return false;
    }
    sql=QString("insert into user_info(name,pwd) values('%1','%2')").arg(caName).arg(caPwd);
    return q.exec(sql);
}

bool OperateDB::handleLogin(const char *caName, const char *caPwd)
{
    if(caName ==nullptr || caPwd ==nullptr) return false;
    QSqlQuery q;
    QString sql = QString("select * from user_info where name='%1' and pwd='%2'").arg(caName).arg(caPwd);
    qDebug()<<"用户名和密码是否正确sql"<<sql;
    if(!q.exec(sql) || !q.next()) return false;
    sql = QString("update user_info set online=1 where name='%1' and pwd='%2'").arg(caName).arg(caPwd);
    qDebug()<<"设置在线状态sql"<<sql;
    return q.exec(sql);
}

void OperateDB::handleOffline(const char *caName)
{
    if(caName ==nullptr) return ;
    QSqlQuery q;
    QString sql = QString("update user_info set online=0 where name='%1'").arg(caName);
    qDebug() <<"handleOffline处理下线"<<sql;
    bool ret=q.exec(sql);
    qDebug() <<"handleOffline ret:"<<ret;
}

int OperateDB::handleFindUser(const char *caName)
{
    if(caName ==nullptr) return -1;
    QSqlQuery q;
    QString sql = QString("select online from user_info where name='%1'").arg(caName);
    qDebug() <<"handleFindUser sql:"<<sql;
    if(!q.exec(sql)) return -1;
    if(q.next())//用户存在返回在线状态
    {
        return q.value(0).toInt();
    }
    return 2;
}

QStringList OperateDB::handleOnlineUser()
{
    QSqlQuery q;
    QString sql = QString("select name from user_info where online=1");
    q.exec(sql);
    QStringList resList;
    while(q.next()){
        resList.append(q.value(0).toString());
    }
    return resList;
}

int OperateDB::handleAddFriend(const char *caCurName, const char *caTarName)
{
    if(caCurName ==nullptr || caTarName ==nullptr) return -1;
    QString sql = QString(R"(
                          select * from friend where
                          (user_id=(select id from user_info where name='%1' ) and friend_id=(select id from user_info where name='%2' ))
                          or
                          (user_id=(select id from user_info where name='%2' ) and friend_id=(select id from user_info where name='%1' ))
                          )").arg(caCurName).arg(caTarName);
    qDebug() <<"判断是否是好友"<<sql;
    QSqlQuery q;
    q.exec(sql);
    if(q.next()) return -2;//有结果说明两人已经是好友了
    sql=QString("select online from user_info where name='%1'").arg(caTarName);
    qDebug() <<"查询对方是否在线"<<sql;
    q.exec(sql);
    if(q.next()) return q.value(0).toInt();//返回online字段的值
    return -1;
}

bool OperateDB::handleAddFriendAgree(const char *caCurName, const char *caTarName)//在friend表中插入一条记录
{
    if(caCurName ==nullptr || caTarName ==nullptr) return false;
    QString sql = QString(R"(
                          insert into friend(user_id,friend_id)
                          select u1.id,u2.id
                          from user_info u1,user_info u2
                          where u1.name='%1' and u2.name='%2'
                          )").arg(caCurName).arg(caTarName);
    QSqlQuery q;
    return q.exec(sql);
}

QStringList OperateDB::handleFlushFriend(const char *caCurName)
{
    QStringList res;
    QString sql = QString(R"(
                          select name from user_info
                          where id in
                          ( select friend_id from friend where user_id=(select id from user_info where name = '%1')
                            union
                            select user_id from friend where friend_id=(select id from user_info where name = '%1')
                          ) and online=1;
                          )").arg(caCurName);
    qDebug() <<"取出当前用户好友列表"<<sql;
    QSqlQuery q;
    q.exec(sql);
    while(q.next()){
        res.append(q.value(0).toString());
    }
    return res;
}

bool OperateDB::handleDeleteFriend(const char *caCurName, const char *caTarName)
{
    if(caCurName ==nullptr || caTarName ==nullptr) return false;
    QString sql = QString(R"(
                          delete from friend where
                          (user_id=(select id from user_info where name='%1' ) and friend_id=(select id from user_info where name='%2' ))
                          or
                          (user_id=(select id from user_info where name='%2' ) and friend_id=(select id from user_info where name='%1' ))
                          )").arg(caCurName).arg(caTarName);
    qDebug() <<"删除选中好友"<<sql;
    QSqlQuery q;
    return q.exec(sql);
}


OperateDB::OperateDB(QObject *parent) : QObject(parent)
{
    m_db = QSqlDatabase::addDatabase("QMYSQL");
}
