#include "protocol.h"
#include <string.h>
#include <stdlib.h>

// 统一构造函数：两端只保留这一份实现，构造即清零，避免 caData 带脏数据
PDU *mkPDU(uint uiMsgLen)
{
    uint uiTotalLen = uiMsgLen + sizeof(PDU);
    PDU* pdu = (PDU*)malloc(uiTotalLen);
    if(pdu == nullptr) {
        exit(1);
    }
    memset(pdu, 0, uiTotalLen);
    pdu->uiTotalLen = uiTotalLen;
    pdu->uiMsgLen = uiMsgLen;
    return pdu;
}
