
//*******************************************************************************************************
//*******************************************************************************************************
//
//      Name:       HWInterface.H
//      Purpose:    Header for CPU<->Hardware Interface
//      Author:     Paul Robson
//      Date:       3rd January 2014
//
//*******************************************************************************************************
//*******************************************************************************************************

#ifndef _HWINTERFACE_H
#define _HWINTERFACE_H
namespace microvision {

void HWISynchronise(int framesPerSecond);
void HWISetDataLines(int nibble);
int HWIReadKeypadColumn(int column);
void HWISetLatchPulse(int level);
void HWISetNotDataClock(int level);
// void HWISetSpeakerLine(int level,long microseconds);
void HWISetSpeakerLine(int level, int64_t microseconds);
int HWIReadLCDRow(int row);
void HWISetRotaryControlLine(int level,long microseconds);
BOOL HWIRotaryControlTimeOut(long microseconds);

BOOL XHWIReadKeypad(int col,int row);
void XHWISetPitch(int frequency);
void XHWISynchronise(int milliseconds);
int XHWIGetRotaryControl(void);

#endif
}