/*
   Copyright 2022 Adam McDaniel

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.
*/

#ifndef THEMES_H
#define THEMES_H

#include "game.h"
#include "stage.h"

typedef struct theme {
    enum STAGE stage;
    const unsigned char* score;
    void (*pattern)(void);
} theme_t;

typedef struct themes {
    const char*    title;
    const theme_t* theme;
    const uint8_t  total_stages;
    void (*game_start)(void);
    bool (*game_step)(uint32_t);
} themes_t;

// Music only should be included by game.c, not by other files that are only
// interested in the theme struct and total themes available
//
// One solution would be to move the below block to a new themes.c, but
// it's bad practice to call "#include <theme.c>" from game.c.
#ifdef INCLUDE_THEME_MUSIC_AND_PATTERNS

#include "music/smb.h"
#include "music/smb2.h"
#include "music/smb3.h"
#include "music/smw.h"
#include "music/sm64.h"
#include "music/smbw.h"
#include "music/loz.h"
#include "music/tet.h"
#include "patterns.h"

const theme_t theme_smb[] = {
    { STAGE_level_1,  smb_overworld,    patterns_ribbon },
    { STAGE_level_2,  smb_underworld,   patterns_tunnel },
    { STAGE_level_3,  smb_underwater,   patterns_water },
    { STAGE_level_4,  smb_castle,       patterns_fire },
    { STAGE_block,    smb_block,        patterns_bump },
    { STAGE_1up,      smb_1up,          patterns_checker_tunnel },
    { STAGE_powerup,  smb_powerup,      patterns_grow },
    { STAGE_starman,  smb_starman,      patterns_flare },
    { STAGE_warning,  smb_warning,      patterns_beacon },
    { STAGE_success,  smb_flagpole,     patterns_bars },
    { STAGE_clear,    smb_course_clear, patterns_fireworks },
    { STAGE_death,    smb_death,        patterns_drain },
    { STAGE_gameover, smb_gameover,     patterns_embers },
    { STAGE_fanfare,  smb_fanfare,      patterns_rotozoom },
    { STAGE_ending,   smb_ending,       patterns_kaleidoscope },
};

const theme_t theme_smb2[] = {
    { STAGE_level_1,  smb2_intro,       patterns_bars },
    { STAGE_level_2,  smb2_overworld,   patterns_ribbon },
    { STAGE_level_3,  smb2_underworld,  patterns_tunnel },
    { STAGE_level_4,  smb2_boss,        patterns_fire },
    { STAGE_block,    smb_block,        patterns_bump },      // Fallback to SMB
    { STAGE_1up,      smb_1up,          patterns_checker_tunnel },  // Fallback to SMB
    { STAGE_powerup,  smb_powerup,      patterns_grow },      // Fallback to SMB
    { STAGE_starman,  smb_starman,      patterns_flare },     // Fallback to SMB
    { STAGE_warning,  NULL,             NULL },               // There is no time warning in SMB2
    { STAGE_success,  smb_flagpole,     patterns_bars },      // Fallback to SMB
    { STAGE_clear,    smb2_clear,       patterns_fireworks },
    { STAGE_death,    smb2_death,       patterns_drain },
    { STAGE_gameover, smb2_gameover,    patterns_embers },
    { STAGE_fanfare,  smb2_fanfare,     patterns_rotozoom },
    { STAGE_ending,   smb2_ending,      patterns_kaleidoscope },
};

const theme_t theme_smb3[] = {
    { STAGE_level_1,  smb3_overworld,   patterns_ribbon },
    { STAGE_level_2,  smb3_athletic,    patterns_comets },
    { STAGE_level_3,  smb3_underwater,  patterns_water },
    { STAGE_level_4,  smb3_castle,      patterns_fire },
    { STAGE_block,    smb_block,        patterns_bump },      // Fallback to SMB
    { STAGE_1up,      smb_1up,          patterns_checker_tunnel },  // Fallback to SMB
    { STAGE_powerup,  smb_powerup,      patterns_grow },      // Fallback to SMB       
    { STAGE_starman,  smb3_warp_zone,   patterns_flare },
    { STAGE_warning,  smb_warning,      patterns_beacon },    // Fallback to SMB
    { STAGE_success,  smb_block,        patterns_bars },      // No real "success" sound, so instead just bump the block
    { STAGE_clear,    smb3_course_clear,patterns_fireworks },
    { STAGE_death,    smb_death,        patterns_drain },     // Fallback to SMB
    { STAGE_gameover, smb3_gameover,    patterns_embers },
    { STAGE_fanfare,  smb3_fanfare,     patterns_rotozoom },
    { STAGE_ending,   smb3_ending,       patterns_kaleidoscope },
};

const theme_t theme_smw[] = {
    { STAGE_level_1,  smw_overworld,    patterns_ribbon },
    { STAGE_level_2,  smw_athletic,     patterns_comets },
    { STAGE_level_3,  smw_underwater,   patterns_water },
    { STAGE_level_4,  smw_castle,       patterns_fire },
    { STAGE_block,    smb_block,        patterns_bump },      // Fallback to SMB
    { STAGE_1up,      smb_1up,          patterns_checker_tunnel },
    { STAGE_powerup,  smb_powerup,      patterns_grow },      // Fallback to SMB
    { STAGE_starman,  smw_bonus,        patterns_flare },
    { STAGE_warning,  smb_warning,      patterns_beacon },    // Fallback to SMB
    { STAGE_success,  smb_block,        patterns_bars },      // Fallback to SMB
    { STAGE_clear,    smw_course_clear, patterns_fireworks },
    { STAGE_death,    smw_death,        patterns_drain },
    { STAGE_gameover, smw_gameover,     patterns_embers },
    { STAGE_fanfare,  smw_world_clear,  patterns_rotozoom },
    { STAGE_ending,   smw_ending,       patterns_kaleidoscope },
};

const theme_t theme_sm64[] = {
    { STAGE_level_1,  sm64_overworld,   patterns_ribbon },
    { STAGE_level_2,  sm64_peach_castle, patterns_bars },
    { STAGE_level_3,  sm64_slide,       patterns_comets },
    { STAGE_level_4,  sm64_bowser,      patterns_fire },
    { STAGE_block,    smb_block,        patterns_bump },      // Fallback to SMB
    { STAGE_1up,      smb_1up,          patterns_checker_tunnel },  // Fallback to SMB
    { STAGE_powerup,  smb_powerup,      patterns_grow },      // Fallback to SMB
    { STAGE_starman,  smb_starman,      patterns_flare },     // Fallback to SMB
 // { STAGE_starman,  sm64_wing_cap,    patterns_flare },   // FIXME: wingcap is too long and tones are bad
    { STAGE_warning,  NULL,             NULL },               // There is no time warning in SM64
    { STAGE_success,  smb_block,        patterns_bars },      // Fallback to SMB
    { STAGE_clear,    sm64_course_clear, patterns_fireworks },
    { STAGE_death,    smb_death,        patterns_drain },     // Fallback to SMB
    { STAGE_gameover, sm64_gameover,    patterns_embers },
    { STAGE_fanfare,  sm64_world_clear, patterns_rotozoom },
    { STAGE_ending,   sm64_ending,      patterns_kaleidoscope },
};

const theme_t theme_smbw[] = {
    { STAGE_level_1,  smbw_overworld,       patterns_ribbon },
    { STAGE_level_2,  smbw_piranha_plants,  patterns_comets },
    { STAGE_level_3,  smbw_maw_maw_mouthful, patterns_bars },
    { STAGE_level_4,  smbw_castle_boss,     patterns_fire },
    { STAGE_block,    smb_block,            patterns_bump },      // Fallback to SMB
    { STAGE_1up,      smb_1up,              patterns_checker_tunnel },  // Fallback to SMB
    { STAGE_powerup,  smb_powerup,          patterns_grow },      // Fallback to SMB
    { STAGE_starman,  smbw_wonder_flower,   patterns_flare },
    { STAGE_warning,  NULL,                 NULL },               // There is no time warning
    { STAGE_success,  smb_flagpole,         patterns_bars },      // Fallback to SMB
    { STAGE_clear,    smbw_course_clear,    patterns_fireworks },
    { STAGE_death,    smw_death,            patterns_drain },     // Fallback to SMW
    { STAGE_gameover, smbw_gameover,        patterns_embers },
    { STAGE_fanfare,  smbw_course_clear,    patterns_fireworks }, // Cannot find good end-of-game fanfare music yet
    { STAGE_ending,   smbw_peaches,         patterns_kaleidoscope },
};

const theme_t theme_loz[] = {
    { STAGE_level_1,  loz_overworld,    patterns_ribbon },
    { STAGE_level_2,  loz_kokiri,       patterns_bars },
    { STAGE_level_3,  loz_lost_woods,   patterns_comets },
    { STAGE_level_4,  loz_castle,       patterns_fire },
    { STAGE_block,    smb_block,        patterns_bars },
    { STAGE_1up,      loz_secret,       patterns_checker_tunnel },
    { STAGE_success,  loz_treasure_chest, patterns_chest },
    { STAGE_clear,    loz_item,         patterns_item },
    { STAGE_death,    loz_death,        patterns_drain },
    { STAGE_gameover, loz_gameover,     patterns_embers },
    { STAGE_fanfare,  loz_get_master_sword, patterns_sword },
    { STAGE_ending,   loz_course_clear, patterns_kaleidoscope },
};

const theme_t theme_tet[] = {
    { STAGE_level_1,  tet_theme_a,      patterns_tetris_gradient },
    { STAGE_level_2,  tet_theme_b,      patterns_tetris_fire },
    { STAGE_level_3,  tet_sugar_plum,   patterns_tetris_star },
    { STAGE_gameover, tet_game_over,    patterns_falling_stars },
};

#else

extern const theme_t theme_smb[];
extern const theme_t theme_smb2[];
extern const theme_t theme_smb3[];
extern const theme_t theme_smw[];
extern const theme_t theme_sm64[];
extern const theme_t theme_smbw[];
extern const theme_t theme_loz[];
extern const theme_t theme_tet[];

#endif

static const themes_t themes[] = {
    { "Mario1",      theme_smb,  15, game_smb_start, game_smb_step_sequence },
    { "Mario2",      theme_smb2, 15, game_smb_start, game_smb_step_sequence },
    { "Mario3",      theme_smb3, 15, game_smb_start, game_smb_step_sequence },
    { "MarioWorld",  theme_smw,  15, game_smb_start, game_smb_step_sequence },
    { "Mario64",     theme_sm64, 15, game_smb_start, game_smb_step_sequence },
    { "MarioWonder", theme_smbw, 15, game_smb_start, game_smb_step_sequence },
    { "Zelda",       theme_loz,  12, game_loz_start, game_loz_step_sequence },
    { "Tetris",      theme_tet,   4, game_tet_start, game_tet_step_sequence },
};

#define TOTAL_THEMES_AVAILABLE 8

const theme_t* themes_load_stage(const char* title, enum STAGE stage);

#endif
