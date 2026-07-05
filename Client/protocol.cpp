#include "protocol.h"
#include "string.h"
#include "stdlib.h"

PDU *mkPDU(uint uiMsgLen)//PDU初始化函数实现
{
    uint uiTotalLen=uiMsgLen+sizeof(PDU);//计算总长度
    PDU* pdu=(PDU*)malloc(uiTotalLen);//malloc一个对象申请空间
    if(pdu==nullptr) exit(1);//如果pdu为空说明malloc失败退出程序
    memset(pdu, 0, uiTotalLen);
    pdu->uiTotalLen=uiTotalLen;
    pdu->uiMsgLen=uiMsgLen;
    return pdu;
}
