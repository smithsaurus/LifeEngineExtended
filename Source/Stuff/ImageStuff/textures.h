// This is an open source non-commercial project. Dear PVS-Studio, please check it.

// PVS-Studio Static Code Analyzer for C, C++, C#, and Java: http://www.viva64.com

//
// Created by spaceeye on 05.06.22.
//

#ifndef THELIFEENGINECPP_TEXTURES_H
#define THELIFEENGINECPP_TEXTURES_H

#include <vector>
#include <array>

namespace Textures {
struct color {
    unsigned char r{0};
    unsigned char g{0};
    unsigned char b{0};
};

// Eye texture colours ("bioluminescent" palette: pale cyan eye, dark navy pupil).
#define BLACK1 color{6,   12,  22}
#define BLACK2 color{30,  50,  80}
#define GRAY1  color{200, 240, 255}
#define GRAY2  color{150, 210, 235}
#define GRAY3  color{165, 220, 240}

struct TextureHolder {
    int width;
    int height;
    std::vector<color> texture;
};

const std::array<TextureHolder, 9> default_holders {
        TextureHolder{1, 1, std::vector<color>{color{6,  12,  22}}}, //EmptyBlock    deep navy
        TextureHolder{1, 1, std::vector<color>{color{255,190, 90}}}, //MouthBlock    warm gold
        TextureHolder{1, 1, std::vector<color>{color{0,  200,170}}}, //ProducerBlock teal
        TextureHolder{1, 1, std::vector<color>{color{90, 140,255}}}, //MoverBlock    electric blue
        TextureHolder{1, 1, std::vector<color>{color{255,70, 140}}}, //KillerBlock   magenta
        TextureHolder{1, 1, std::vector<color>{color{160,120,255}}}, //ArmorBlock    violet
        TextureHolder{5, 5, std::vector<color>{GRAY1, GRAY2, BLACK1, GRAY2, GRAY1,
                                               GRAY1, GRAY2, BLACK1, GRAY2, GRAY1,
                                               GRAY1, GRAY2, BLACK1, GRAY2, GRAY1,
                                               GRAY1, GRAY3, BLACK2, GRAY3, GRAY1,
                                               GRAY1, GRAY1, GRAY1,  GRAY1, GRAY1}}, //EyeBlock
        TextureHolder{1, 1, std::vector<color>{color{20, 60,  80}}}, //FoodBlock     faint teal
        TextureHolder{1, 1, std::vector<color>{color{128,128,128}}}, //WallBlock
};

struct TexturesContainer {
    std::array<TextureHolder, 9> textures {default_holders};
};
}

#endif //THELIFEENGINECPP_TEXTURES_H
