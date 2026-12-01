#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Game MlGame;

typedef struct MlSnapshot {
    uint32_t player_count;
    uint32_t current_player;
    uint32_t phase;
    int32_t dice;
    int32_t winner;
    uint32_t consecutive_sixes;
    uint32_t legal_mask;
    int32_t token_progress[16];
    uint32_t finished_count[4];
} MlSnapshot;

MlGame* ml_game_new(uint32_t player_count);
void ml_game_destroy(MlGame* game);
int32_t ml_game_snapshot(const MlGame* game, MlSnapshot* output);
int32_t ml_game_roll(MlGame* game, uint32_t roll);
int32_t ml_game_move(MlGame* game, uint32_t token_index);

#ifdef __cplusplus
}
#endif
