#include "rdstext.h"
#include "rdstext_tables.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
#ifdef ESP32
#include <esp_heap_caps.h>
#endif

// AAD: the names and values of rdstext.js. Lower gives more text and more wrong letters
// TEXT values are the lead over the next best block, as a natural logarithm
static const float TEXT_DOUBTFUL = 2.2f;      // Shown as doubtful from here
static const float TEXT_CERTAIN = 5.0f;       // Shown as certain from here
static const float B_CERTAIN = 0.6f;          // How likely the group type and text position have to be, 0 to 1
static const float RT_DOUBTFUL = 2.3f;        // The same two for RT only
static const float RT_B_CERTAIN = 0.6f;

static const float TEXT_MEMORY = 16;          // Repeats that a sum follows
static const float TEXT_CHANGE = 3;           // Lead of "this is another text" that makes a sum start again
static const float PLACE_SURE = 0.999f;       // Text of a less likely block B needs a second group to confirm it
static const float SERVICE_CERTAIN = 0.99f;   // For TP and PTY
static const float SERVICE_KEEP = 0.97f;
static const uint8_t SERVICE_PAUSE = 8;       // Groups between two checks when TP and PTY are certain
static const float TYPE_WEIGHT = 20;          // Groups after which the usual ones of the station count more than the shares
static const float TYPE_KEEP = 0.997f;
static const float OTHER_SHARE = 0.37f / 29;
static const float RECEPTION_CHANGE = 0.2f;   // How often the reception is different in the next block
static const float RECEPTION_MEMORY = 60;     // Groups that the usual reception follows
static const float LEAST_RECEPTION = 1e-12f;  // Hours of perfect reception would make the others 0 for good

static const uint8_t KINDS = 32;              // Group type and version
static const uint8_t PLACES = 32;             // The last 5 bits of block B
static const uint8_t TEXT_KINDS[3] = {0, 1, 4};  // 0A, 0B and 2A, which have the text
static const uint16_t OFFSET[5] = {0x0FC, 0x198, 0x168, 0x1B4, 0x350};  // A, B, C, D, C'

static inline float ToFloat(uint32_t bits) {
  float value;
  memcpy(&value, &bits, sizeof(value));
  return value;
}

static inline uint32_t ToBits(float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  return bits;
}

static uint16_t Syndrome(uint32_t word) {
  for (int8_t i = 25; i >= 10; i--) if (word & (1UL << i)) word ^= 0x5B9UL << (i - 10);
  return word;
}

static uint32_t ToLevels(uint32_t word) {
  uint32_t result = 0, level = 0;
  for (int8_t i = 25; i >= 0; i--) {
    level ^= (word >> i) & 1;
    result = result << 1 | level;
  }
  return result;
}

static inline uint32_t FromLevels(uint32_t levels) {
  return (levels ^ levels >> 1) & 0x3FFFFFF;
}

static inline uint8_t Distance(uint32_t one, uint32_t other) {
  uint8_t errors = __builtin_popcount(one ^ other);
  return errors > 13 ? 27 - errors : errors;
}

static inline uint32_t LevelsOfB(uint8_t service, uint16_t type) {
  return SERVICE_LEVELS[service] ^ TYPE_LEVELS[type >> 5] ^ LOW_LEVELS[type & 31];
}

void RdsText::clearSums(uint8_t first, uint8_t count) {
  for (uint8_t i = first; i < first + count; i++) {
    TextSum &sum = store->sums[i];
    for (uint8_t j = 0; j < LEVELS; j++) sum.total[j] = 0;
    sum.confirmed = 0;
    doubted[i / 32] &= ~(1UL << i % 32);
  }
}

void RdsText::clearData() {
  static_assert(RECEPTIONS == RATE_COUNT, "rdstext_tables.h does not fit rdstext.h");
  RdsRaw::clearData();
#ifdef ESP32
  if (!store) store = (Store *)heap_caps_malloc(sizeof(Store), MALLOC_CAP_32BIT);
#else
  if (!store) store = (Store *)malloc(sizeof(Store));
#endif
  if (!store) return;
  clearSums(0, TEXT_SUMS);
  textSumFlag = 2;
  for (uint8_t i = 0; i < SERVICES; i++) serviceScores[i] = 0;
  likelyService = 0;
  serviceCertain = false;
  servicePause = 0;
  seenCount = 0;
  seenSum = 0;
  seenScale = 1;
  for (uint8_t i = 0; i < RECEPTIONS; i++) reception[i] = usualReception[i] = 1.0f / RECEPTIONS;
}

uint16_t RdsText::knownStation() const {
  if (summed && phase == foundPosition) return foundStation;
  return confirmed && known(0, station) ? station : 0;
}

void RdsText::setLevel(uint8_t number, uint8_t level) {
  uint8_t place = 6 - 2 * number;
  current.errors = (current.errors & ~(3 << place)) | level << place;
}

void RdsText::finishGroup() {
  uint16_t pi = store ? knownStation() : 0;
  if (pi == 0) {
    RdsRaw::finishGroup();
    return;
  }
  if (summed && phase == foundPosition) {
    if (current.errors >> 6 > 1) {
      current.block[0] = pi;
      setLevel(0, 1);
    } else if (current.block[0] != pi) {
      setLevel(0, 2);
    }
  }
  if (words[0] == 0 || words[1] == 0) return;                                                    // The first group can start halfway

  nextBlock();
  uint32_t good = (uint32_t)pi << 10;
  good |= Syndrome(good) ^ OFFSET[0];
  observe(ERROR_CHANCES[Distance(ToLevels(words[0]), ToLevels(good))]);
  for (uint8_t i = 0; i < RECEPTIONS; i++) {
    usualReception[i] += (reception[i] - usualReception[i]) / RECEPTION_MEMORY;
    if (usualReception[i] < LEAST_RECEPTION) usualReception[i] = LEAST_RECEPTION;
  }

  nextBlock();
  uint32_t received = ToLevels(words[1]);
  int16_t type = findB(received);
  uint16_t b = current.block[1];
  observe(type < 0 ? flipsOf(1, OFFSET[1]) : ERROR_CHANCES[Distance(received, LevelsOfB(b >> 5 & 63, type))]);

  nextBlock();
  observe(flipsOf(2, OFFSET[b & 0x0800 ? 4 : 2]));
  float errorC = errorRate();
  nextBlock();
  observe(flipsOf(3, OFFSET[3]));
  float errorD = errorRate();

  if (type < 0) return;
  uint8_t kind = type >> 5;
  if (kind <= 1) {
    sumText(3, b & 3, errorD, 0, NAME_SUMS, TEXT_DOUBTFUL);
  } else if (kind == 4) {
    if (placeChance < RT_B_CERTAIN) {
      current.block[2] = current.block[3] = 0;
      current.errors |= 0x0F;                                                                    // Blocks C and D are not usable
      return;
    }
    uint8_t flag = b >> 4 & 1;
    if (flag != textSumFlag) {
      clearSums(NAME_SUMS, TEXT_SUMS - NAME_SUMS);
      textSumFlag = flag;
    }
    uint8_t index = NAME_SUMS + 2 * (b & 15);
    sumText(2, index, errorC, index, 1, RT_DOUBTFUL);
    sumText(3, index + 1, errorD, index + 1, 1, RT_DOUBTFUL);
  }
}

void RdsText::nextBlock() {
  for (uint8_t i = 0; i < RECEPTIONS; i++) reception[i] += (usualReception[i] - reception[i]) * RECEPTION_CHANGE;
}

void RdsText::observe(const float *chances) {
  float sum = 0;
  for (uint8_t i = 0; i < RECEPTIONS; i++) {
    reception[i] *= chances[i];
    sum += reception[i];
  }
  for (uint8_t i = 0; i < RECEPTIONS; i++) reception[i] /= sum;
}

float RdsText::errorRate() const {
  float sum = 0;
  for (uint8_t i = 0; i < RECEPTIONS; i++) sum += reception[i] * RATES[i];
  return sum;
}

// For a block that is not known: the fewest wrong levels that make it a good one
const float *RdsText::flipsOf(uint8_t number, uint16_t offset) const {
  uint16_t wrong = Syndrome(words[number]) ^ offset;
  uint8_t fewest = 4;
  if (wrong == 0) {
    fewest = 0;
  } else {
    if (PAIR_START[wrong] != PAIR_START[wrong + 1]) fewest = 2;
    for (uint8_t i = 0; i < LEVELS && fewest != 1; i++) {
      uint16_t rest = wrong ^ FLIP[i];
      if (rest == 0) fewest = 1;
      else if (fewest > 3 && PAIR_START[rest] != PAIR_START[rest + 1]) fewest = 3;
    }
  }
  return FLIP_CHANCES[fewest];
}

// What a block B of this kind counts before any came. The amounts that came are added to it
float RdsText::usualShare(uint8_t kind) const {
  float share = kind == 0 || kind == 4 ? 0.3f : kind == 1 ? 0.03f : OTHER_SHARE;
  return TYPE_WEIGHT * share / PLACES;
}

void RdsText::rememberType(uint16_t type, float amount) {
  seenScale /= TYPE_KEEP;
  seenSum = seenSum * TYPE_KEEP + amount;
  uint8_t place = 0, least = 0;
  while (place < seenCount && store->seenType[place] != type) {
    if (ToFloat(store->seenAmount[place]) < ToFloat(store->seenAmount[least])) least = place;
    place++;
  }
  float before = 0;
  if (place < seenCount) before = ToFloat(store->seenAmount[place]);
  else if (seenCount < KEPT_TYPES) seenCount++;
  else place = least;
  store->seenType[place] = type;
  store->seenAmount[place] = ToBits(before + amount * seenScale);
  if (seenScale > 1000) {
    for (uint8_t i = 0; i < seenCount; i++) store->seenAmount[i] = ToBits(ToFloat(store->seenAmount[i]) / seenScale);
    seenScale = 1;
  }
}

// TP and PTY are the same in all groups, so many groups together give them
void RdsText::findService(uint32_t received, const float *chances) {
  if (serviceCertain && ++servicePause < SERVICE_PAUSE) return;
  float keep = SERVICE_KEEP;
  if (serviceCertain) keep = powf(SERVICE_KEEP, SERVICE_PAUSE);
  servicePause = 0;

  float shares[3][PLACES];
  for (uint8_t i = 0; i < 3; i++) for (uint8_t j = 0; j < PLACES; j++) shares[i][j] = usualShare(TEXT_KINDS[i]);
  for (uint8_t k = 0; k < seenCount; k++) {
    uint16_t type = store->seenType[k];
    for (uint8_t i = 0; i < 3; i++) if (type >> 5 == TEXT_KINDS[i]) shares[i][type & 31] += ToFloat(store->seenAmount[k]) / seenScale;
  }
  const float all = TYPE_WEIGHT + seenSum;
  const float others = OTHER_SHARE * 29 * 2 / 134217728.0f * all;                                // By chance, 1 in 2^27

  float highest = -1e30f;
  for (uint8_t service = 0; service < SERVICES; service++) {
    float sum = others;
    for (uint8_t i = 0; i < 3; i++) {
      uint32_t levels = received ^ SERVICE_LEVELS[service] ^ TYPE_LEVELS[TEXT_KINDS[i]];
      for (uint8_t j = 0; j < PLACES; j++) sum += shares[i][j] * chances[Distance(levels, LOW_LEVELS[j])];
    }
    serviceScores[service] = serviceScores[service] * keep + logf(sum / all);
    if (serviceScores[service] > highest) {
      highest = serviceScores[service];
      likelyService = service;
    }
  }
  float total = 0;
  for (uint8_t i = 0; i < SERVICES; i++) {
    serviceScores[i] -= highest;
    total += expf(serviceScores[i]);
  }
  serviceCertain = 1 / total >= SERVICE_CERTAIN;
}

// Every possible block B gets a chance from its wrong levels and how often it came before. Returns the type or -1
int16_t RdsText::findB(uint32_t received) {
  uint8_t level = current.errors >> 4 & 3;
  uint16_t direct = (current.block[1] >> 11) << 5 | (current.block[1] & 31);
  float chances[14];
  for (uint8_t i = 0; i < 14; i++) {
    chances[i] = 0;
    for (uint8_t j = 0; j < RECEPTIONS; j++) chances[i] += ERROR_CHANCES[i][j] * reception[j];
  }
  findService(received, chances);

  placeSure = level == 0;
  placeChance = 1;
  if (level == 0) {
    rememberType(direct, 1);
    return direct;
  }
  if (!serviceCertain) return level == 1 ? direct : -1;

  float total = 0, best = 0;
  uint16_t found = 0;
  for (uint8_t kind = 0; kind < KINDS; kind++) {
    uint32_t levels = received ^ SERVICE_LEVELS[likelyService] ^ TYPE_LEVELS[kind];
    float share = usualShare(kind);
    for (uint8_t j = 0; j < PLACES; j++) {
      float chance = share * chances[Distance(levels, LOW_LEVELS[j])];
      total += chance;
      if (chance > best) {
        best = chance;
        found = kind << 5 | j;
      }
    }
  }
  for (uint8_t k = 0; k < seenCount; k++) {
    uint16_t type = store->seenType[k];
    float likely = chances[Distance(received, LevelsOfB(likelyService, type))];
    float more = ToFloat(store->seenAmount[k]) / seenScale * likely;
    float chance = usualShare(type >> 5) * likely + more;
    total += more;
    if (chance > best) {
      best = chance;
      found = type;
    }
  }
  if (best < B_CERTAIN * total) {
    if (level == 1) setLevel(1, 2);
    return -1;
  }
  placeChance = best / total;
  placeSure = placeChance >= PLACE_SURE;
  rememberType(found, placeChance);
  current.block[1] = (found >> 5) << 11 | likelyService << 5 | (found & 31);
  setLevel(1, 1);
  return found;
}

// Above 0 when these levels look like the text in the sum, below 0 when they look like another one
float RdsText::fits(const TextSum &sum, uint32_t received, float error) const {
  float same = 0, inverse = 0;
  for (uint8_t i = 0; i < LEVELS; i++) {
    float one = 1 / (1 + expf(-ToFloat(sum.total[i])));
    float p = one * (1 - error) + (1 - one) * error;
    float right = logf(2 * p), wrong = logf(2 * (1 - p));
    bool bit = received >> i & 1;
    same += bit ? right : wrong;
    inverse += bit ? wrong : right;
  }
  float most = same > inverse ? same : inverse;
  return most + logf((1 + expf(-fabsf(same - inverse))) / 2);
}

struct Cheapest {
  float best = 1e30f, second = 1e30f;
  uint32_t flips = 0;
  void test(float cost, uint32_t which) {
    if (cost < best) {
      second = best;
      best = cost;
      flips = which;
    } else if (cost < second) {
      second = cost;
    }
  }
};

// The most likely block in a sum, and its lead over the next one
uint16_t RdsText::decode(const TextSum &sum, uint16_t offset, float &lead) const {
  float size[LEVELS], weakest[5] = {1e30f, 1e30f, 1e30f, 1e30f, 1e30f};
  uint32_t levels = 0;
  for (int8_t i = LEVELS - 1; i >= 0; i--) {
    float value = ToFloat(sum.total[i]);
    levels = levels << 1 | (value > 0);
    size[i] = fabsf(value);
    float next = size[i];
    for (uint8_t j = 0; j < 5; j++) {
      if (next < weakest[j]) {
        float other = weakest[j];
        weakest[j] = next;
        next = other;
      }
    }
  }
  const uint16_t wrong = Syndrome(FromLevels(levels)) ^ offset;

  // Every way to make it a good block with up to 4 levels the other way around
  Cheapest way;
  if (wrong == 0) way.test(0, 0);
  for (uint16_t k = PAIR_START[wrong]; k < PAIR_START[wrong + 1]; k++) {
    uint8_t a = PAIRS[k] >> 8, b = PAIRS[k] & 255;
    way.test(size[a] + size[b], 1UL << a | 1UL << b);
  }
  for (uint8_t i = 0; i < LEVELS; i++) {
    uint16_t rest = wrong ^ FLIP[i];
    if (rest == 0) way.test(size[i], 1UL << i);
    for (uint16_t k = PAIR_START[rest]; k < PAIR_START[rest + 1]; k++) {
      uint8_t a = PAIRS[k] >> 8, b = PAIRS[k] & 255;
      if (a > i) way.test(size[i] + size[a] + size[b], 1UL << i | 1UL << a | 1UL << b);
    }
    for (uint8_t j = i + 1; j < LEVELS; j++) {
      uint16_t last = rest ^ FLIP[j];
      for (uint16_t k = PAIR_START[last]; k < PAIR_START[last + 1]; k++) {
        uint8_t a = PAIRS[k] >> 8, b = PAIRS[k] & 255;
        if (a > j) way.test(size[i] + size[j] + size[a] + size[b], 1UL << i | 1UL << j | 1UL << a | 1UL << b);
      }
    }
  }
  // Blocks that need 5 or more are not tried, this is the least they can cost
  float least = weakest[0] + weakest[1] + weakest[2] + weakest[3] + weakest[4];
  if (least < way.best) least = way.best;
  lead = (way.second < least ? way.second : least) - way.best;
  return FromLevels(levels ^ way.flips) >> 10;
}

// With another text the sums from first on start again
void RdsText::sumText(uint8_t number, uint8_t index, float error, uint8_t first, uint8_t count, float doubtful) {
  TextSum &sum = store->sums[index];
  uint32_t received = ToLevels(words[number]);
  const bool clean = Syndrome(words[number]) == OFFSET[number];
  const uint32_t mark = 1UL << index % 32;
  if (sum.confirmed && fits(sum, received, error) < -TEXT_CHANGE) {
    if (!placeSure && !(doubted[index / 32] & mark)) {
      doubted[index / 32] |= mark;
      current.block[number] = 0;
      setLevel(number, 3);
      return;
    }
    clearSums(first, count);
  }
  doubted[index / 32] &= ~mark;
  if (sum.confirmed < 2) sum.confirmed = sum.confirmed + (placeSure ? 2 : 1);

  float same = 0;
  for (uint8_t i = 0; i < LEVELS; i++) {
    float value = ToFloat(sum.total[i]);
    same += received >> i & 1 ? value : -value;
  }
  if (same < 0) received = ~received;
  const float weight = logf((1 - error) / error);
  for (uint8_t i = 0; i < LEVELS; i++) {
    sum.total[i] = ToBits(ToFloat(sum.total[i]) * (1 - 1 / TEXT_MEMORY) + (received >> i & 1 ? weight : -weight));
  }

  float lead;
  uint16_t data = decode(sum, OFFSET[number], lead);
  const bool usable = lead >= doubtful;
  const bool certain = lead >= TEXT_CERTAIN && sum.confirmed >= 2;
  current.block[number] = usable ? data : 0;
  // The PS on the display never replaces level 0 by the right text of a weaker group
  setLevel(number, !usable ? 3 : !certain ? 2 : clean && placeSure ? 0 : 1);
}
