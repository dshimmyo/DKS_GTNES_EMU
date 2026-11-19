//*******************************************************************************************************
//*******************************************************************************************************
//
//      Name:       Core11.H (TMS1100)
//      Purpose:    CPU Core Header
//      Author:     Paul Robson
//      Date:       2nd January 2014
//
//*******************************************************************************************************
//*******************************************************************************************************

#ifndef _CORE11_H
#define _CORE11_H

namespace microvision {
// void C11_LoadAndReorganise(char *binaryFile);
void C11_LoadAndReorganise(const char *binaryFile);
void C11_Reset();
BOOL C11_Execute(int count);
int C11_ROMCheckSum(void);
void C11_DetectHardware(void);

#endif
}