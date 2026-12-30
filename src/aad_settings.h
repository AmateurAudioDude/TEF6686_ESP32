#ifndef AAD_SETTINGS_H
#define AAD_SETTINGS_H

#include <Arduino.h>

// FM Advanced Settings page (AAD), shown and handled by the setup-page system in gui.cpp
const char* AadText(uint16_t number);
int AadLabel(byte item);
byte AadCurrentValue(byte item);
byte AadValueCount(byte item);
String AadValueText(byte item, byte value);
void AadApply(byte item, byte value);

// PPM Correction on the Audio page (AAD)
String AadPpmText();
void AadPpmChange(bool up);
void AadPpmShow();

#endif
