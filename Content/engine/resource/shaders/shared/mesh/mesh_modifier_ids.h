/**
 * mesh_modifier_ids.h — 메시 모디파이어의 종류 번호와 0 으로 보는 길이. CPU 모디파이어의 등록과 GPU 실행기(mesh_modifier.hlsli)가 같은 글을 읽는다. 점 변형 식은 mesh_modifier_math.hlsli 다.
 */

#ifndef SW_ENGINE_MESH_MODIFIER_IDS_H
#define SW_ENGINE_MESH_MODIFIER_IDS_H

#include "shared/common/shader_shared.h"

// 종류 번호 — GPU 실행기의 switch 와 모디파이어 등록(`SW_GAME_MESH_MODIFIER` 의 마지막 인자, 번호마다 하나인지 단위 테스트가 본다)이 함께 읽는다
#define SW_MODIFIER_BEND                   0
#define SW_MODIFIER_TWIST                  1
#define SW_MODIFIER_TAPER                  2
#define SW_MODIFIER_STRETCH                3
#define SW_MODIFIER_WAVE                   4
#define SW_MODIFIER_RIPPLE                 5
#define SW_MODIFIER_NOISE                  6
#define SW_MODIFIER_MELT                   7
#define SW_MODIFIER_PUSH                   8
#define SW_MODIFIER_POKE                   9
#define SW_MODIFIER_DISPLACE               10
#define SW_MODIFIER_BUBBLE                 11
#define SW_MODIFIER_BULGE                  12
#define SW_MODIFIER_CYLINDRIFY             13
#define SW_MODIFIER_GLOBE                  14
#define SW_MODIFIER_HUMP                   15
#define SW_MODIFIER_RADIAL_SKEW            16
#define SW_MODIFIER_SKEW                   17
#define SW_MODIFIER_SPHERIFY               18
#define SW_MODIFIER_SQUEEZE                19
#define SW_MODIFIER_SCALE                  20
#define SW_MODIFIER_SINUS_CURVE            21
#define SW_MODIFIER_ROLLED                 22
#define SW_MODIFIER_SIMPLE_MOD             23
#define SW_MODIFIER_CRUMPLE                24
#define SW_MODIFIER_DYNAMIC_RIPPLE         25
#define SW_MODIFIER_PAGE_FLIP              26
#define SW_MODIFIER_TREE_BEND              27
#define SW_MODIFIER_VERTEX_NOISE           28
#define SW_MODIFIER_Z_STRETCH_NOISE        29
#define SW_MODIFIER_WAVING                 30
#define SW_MODIFIER_PIVOT_ADJUST           31
#define SW_MODIFIER_DISPLACE_LIMITS        32
#define SW_MODIFIER_BEZIER_ATTRACTOR       33
#define SW_MODIFIER_RUBBER                 34
#define SW_MODIFIER_CURVE_DEFORM           35
#define SW_MODIFIER_CURVE_SCULPT           36
#define SW_MODIFIER_CURVE_SCULPT_LAYERED   37
#define SW_MODIFIER_ROPE_DEFORM            38
#define SW_MODIFIER_PATH_DEFORM            39
#define SW_MODIFIER_WORLD_PATH_DEFORM      40
#define SW_MODIFIER_DISPLACE_RENDER_TARGET 41
#define SW_MODIFIER_DISPLACE_WEB_CAM       42
#define SW_MODIFIER_LATTICE                43
#define SW_MODIFIER_FFD2                   44
#define SW_MODIFIER_FFD3                   45
#define SW_MODIFIER_FFD4                   46
#define SW_MODIFIER_FFD2D                  47
#define SW_MODIFIER_COLLISION_DEFORM       48
#define SW_MODIFIER_HIT_DEFORM             49
#define SW_MODIFIER_CONFORM                50
#define SW_MODIFIER_CONFORM_MULTI          51
#define SW_MODIFIER_POINT_CACHE            52
#define SW_MODIFIER_VERTEX_ANIM            53
#define SW_MODIFIER_PAINT                  54

SW_SHADER_SHARED_BEGIN

SW_SHADER_SHARED_CONSTANT float kModifierEpsilon = 1e-6f; // MathUtil::kEpsilon 과 같다(MeshModifier.cpp 가 견준다)

SW_SHADER_SHARED_END

#endif // SW_ENGINE_MESH_MODIFIER_IDS_H
