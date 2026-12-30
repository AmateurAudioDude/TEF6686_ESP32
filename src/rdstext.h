#ifndef RDSTEXT_H
#define RDSTEXT_H

#include "rdsraw.h"

// AAD: PS and RadioText from many weak groups, on top of rdsraw.cpp. The same as rdstext.js of the TEF Module plugin.
// Follows how good the reception is from block to block, counts every repeat by that, and takes the most likely block
// out of the sum instead of only a perfect one. Until the PI code is known rdsraw.cpp does it.
class RdsText : public RdsRaw {
  protected:
    void clearData() override;
    void finishGroup() override;

  private:
    static const uint8_t LEVELS = 27;
    static const uint8_t RECEPTIONS = 13;
    static const uint8_t SERVICES = 64;       // TP and PTY
    static const uint8_t NAME_SUMS = 4;
    static const uint8_t TEXT_SUMS = 36;      // The last 32 are for the RadioText, 2 per segment
    static const uint8_t KEPT_TYPES = 128;

    // Only words of 32 bits, a float is kept as its bits: see RdsRaw::Memory()
    struct TextSum {
      volatile uint32_t total[LEVELS];
      volatile uint32_t confirmed;            // 0 = empty. From 2 on the place is right, a sure block B counts as 2
    };
    struct Store {
      TextSum sums[TEXT_SUMS];
      volatile uint32_t seenType[KEPT_TYPES]; // Group type, version and the last 5 bits of the blocks B that came
      volatile uint32_t seenAmount[KEPT_TYPES];
    };

    void clearSums(uint8_t first, uint8_t count);
    uint16_t knownStation() const;
    void setLevel(uint8_t number, uint8_t level);
    void nextBlock();
    void observe(const float *chances);
    float errorRate() const;
    const float *flipsOf(uint8_t number, uint16_t offset) const;
    float usualShare(uint8_t kind) const;
    void rememberType(uint16_t type, float amount);
    void findService(uint32_t received, const float *chances);
    int16_t findB(uint32_t received);
    float fits(const TextSum &sum, uint32_t received, float error) const;
    uint16_t decode(const TextSum &sum, uint16_t offset, float &lead) const;
    void sumText(uint8_t number, uint8_t index, float error, uint8_t first, uint8_t count, float doubtful);

    Store *store = nullptr;
    uint8_t textSumFlag;
    uint32_t doubted[2];                      // Per sum: the last group had another text, but its block B was not sure
    float serviceScores[SERVICES];
    uint8_t likelyService;
    bool serviceCertain;
    uint8_t servicePause;
    uint8_t seenCount;
    float seenSum, seenScale;
    float usualReception[RECEPTIONS], reception[RECEPTIONS];
    float placeChance;
    bool placeSure;
};

#endif
