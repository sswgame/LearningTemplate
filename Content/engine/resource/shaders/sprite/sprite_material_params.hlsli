// shader-syntax-check: not-standalone — 스프라이트 셰이더가 SW_MATERIAL_BEGIN 의 중괄호 안 맨 앞에 include 하는 머티리얼 칸이다
// 스프라이트 셰이더(sprite_2d · sprite_2d_lit · sprite_3d_lit)가 함께 갖는 앞 칸. 셰이더마다 다른 칸은 include 뒤에 적는다.
// `_uvRect` · `_swapFrom` · `_swapTo` 는 sprite_common.hlsli 가 읽는다. 칸 이름은 .material 프로퍼티와 같다.

#ifndef SW_SPRITE_MATERIAL_PARAMS_HLSLI
#define SW_SPRITE_MATERIAL_PARAMS_HLSLI
float4 _color;
float4 _uvRect;
float4 _swapFrom0; ///< 팔레트 교체: rgb 원본 색 · a 허용 거리
float4 _swapFrom1;
float4 _swapFrom2;
float4 _swapFrom3;
float4 _swapTo0; ///< rgb 바꿀 색 · a 가 0 이면 그 칸은 꺼짐
float4 _swapTo1;
float4 _swapTo2;
float4 _swapTo3;
uint   _albedoMap;
#endif // SW_SPRITE_MATERIAL_PARAMS_HLSLI
