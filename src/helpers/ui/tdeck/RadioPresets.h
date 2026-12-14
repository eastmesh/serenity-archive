#pragma once

// The MeshCore community's suggested radio settings, as the MeshCore apps offer them
// (https://api.meshcore.nz/api/v1/config, suggested_radio_settings, taken 2026-12-14).
// path_hash_size is 0 where the list doesn't set one (the radio's own setting is kept).

namespace radiopresets {

struct Preset {
  const char* title;
  float freq;  // MHz
  float bw;    // kHz
  unsigned char sf;
  unsigned char cr;
  unsigned char path_hash_size;
};

const Preset kPresets[] = {
    {"Australia", 915.800f, 250.0f, 10, 5, 2},
    {"Australia (Narrow)", 916.575f, 62.5f, 7, 7, 2},
    {"Australia (Mid)", 915.075f, 125.0f, 9, 5, 2},
    {"Australia: SA, WA", 923.125f, 62.5f, 8, 8, 2},
    {"Australia: QLD", 923.125f, 62.5f, 8, 5, 2},
    {"Brazil", 923.125f, 62.5f, 8, 8, 0},
    {"Canada", 910.525f, 62.5f, 7, 5, 3},
    {"Costa Rica", 910.525f, 125.0f, 11, 5, 0},
    {"EU/UK (Narrow)", 869.618f, 62.5f, 8, 8, 0},
    {"EU/UK (Deprecated)", 869.525f, 250.0f, 11, 5, 0},
    {"Czech Republic (Narrow)", 869.432f, 62.5f, 7, 5, 2},
    {"EU 433MHz (Long Range)", 433.650f, 250.0f, 11, 5, 0},
    {"EU 433MHz (Narrow)", 433.650f, 62.5f, 8, 8, 0},
    {"Hungary", 869.618f, 62.5f, 7, 5, 2},
    {"Netherlands", 869.618f, 62.5f, 7, 5, 0},
    {"Netherlands (Limburg)", 869.618f, 62.5f, 8, 8, 2},
    {"New Zealand (Narrow)", 917.375f, 62.5f, 7, 5, 2},
    {"New Zealand (Gisborne)", 917.375f, 250.0f, 11, 5, 1},
    {"Portugal 433", 433.375f, 62.5f, 9, 6, 2},
    {"Portugal 868", 869.618f, 62.5f, 7, 6, 2},
    {"Slovakia", 869.618f, 62.5f, 7, 5, 2},
    {"Switzerland", 869.618f, 62.5f, 8, 8, 0},
    {"Thailand", 921.000f, 62.5f, 7, 5, 0},
    {"USA", 910.525f, 62.5f, 7, 5, 0},
    {"USA - Southern California", 927.875f, 62.5f, 7, 5, 3},
    {"Vietnam (Narrow)", 920.250f, 62.5f, 8, 5, 0},
    {"Vietnam (Deprecated)", 920.250f, 250.0f, 11, 5, 0},
};
constexpr int kPresetCount = sizeof(kPresets) / sizeof(kPresets[0]);

}  // namespace radiopresets
