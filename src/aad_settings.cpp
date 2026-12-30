#include "aad_settings.h"
#include "gui.h"
#include "constants.h"

extern volatile int rotarycounter;
void RetuneAM();

enum AadRow { AAD_STEREO, AAD_CONTROL, AAD_LOWLEVEL, AAD_METER, AAD_ROWS };

static const char* const aadTexts[] = {
  "FM Advanced Settings",
  "Stereo Level Range",
  "FM Control Sensitivity",
  "FM Low Level Sensitivity",
  "IARU S-Meter"
};

const char* AadText(uint16_t number) {
  if (number == TEXT_PPM) return "PPM Correction";
  if (number < TEXT_AAD || number >= TEXT_AAD + sizeof(aadTexts) / sizeof(aadTexts[0])) return nullptr;
  return aadTexts[number - TEXT_AAD];
}

int AadLabel(byte item) {
  return item < AAD_ROWS ? TEXT_AAD + 1 + item : 0;
}

byte AadCurrentValue(byte item) {
  switch (item) {
    case AAD_STEREO: return constrain(StereoRange, 6, 30) - 6;
    case AAD_CONTROL: return constrain(ControlSensitivity, 5, 15) - 5;
    case AAD_LOWLEVEL: return constrain(LowLevelSensitivity, 5, 15) - 5;
    case AAD_METER: return MeterMode ? 1 : 0;
  }
  return 0;
}

byte AadValueCount(byte item) {
  switch (item) {
    case AAD_STEREO: return 25;
    case AAD_CONTROL:
    case AAD_LOWLEVEL: return 11;
  }
  return 2;
}

String AadValueText(byte item, byte value) {
  switch (item) {
    case AAD_STEREO: return String(value + 6) + " dB";
    case AAD_CONTROL:
    case AAD_LOWLEVEL: return String((value + 5) * 10) + " %";
  }
  return textUI(value ? 31 : 30);
}

// Applied at once while turning, saved with the other settings when the menu closes
void AadApply(byte item, byte value) {
  switch (item) {
    case AAD_STEREO:
      StereoRange = value + 6;
      radio.setStereoRange(StereoRange);
      break;
    case AAD_CONTROL:
      ControlSensitivity = value + 5;
      radio.setControlSensitivity(ControlSensitivity);
      break;
    case AAD_LOWLEVEL:
      LowLevelSensitivity = value + 5;
      radio.setLowLevelSensitivity(LowLevelSensitivity);
      break;
    case AAD_METER:
      MeterMode = value;
      break;
  }
}

String AadPpmText() {
  return (radio.crystal > 0 ? "+" : "") + String(radio.crystal / 10.0f, 1);
}

// 0.1 ppm, or 1 ppm when the knob is turned fast. The station follows at once, FM is not corrected
void AadPpmChange(bool up) {
  int step = rotarycounter > 2 ? 10 : 1;
  radio.crystal = constrain(radio.crystal + (up ? step : -step), -1000, 1000);
  if (band > BAND_GAP && Demod() != DEMOD_WFM) RetuneAM();
}

void AadPpmShow() {
  OneBigLineSprite.setTextDatum(TL_DATUM);
  OneBigLineSprite.setTextColor(ActiveColor, ActiveColorSmooth, false);
  OneBigLineSprite.drawString("ppm", 155, 0);
  OneBigLineSprite.setTextDatum(TR_DATUM);
  OneBigLineSprite.setTextColor(PrimaryColor, PrimaryColorSmooth, false);
  OneBigLineSprite.drawString(AadPpmText(), 135, 0);
  OneBigLineSprite.pushSprite(24, 118);
}
