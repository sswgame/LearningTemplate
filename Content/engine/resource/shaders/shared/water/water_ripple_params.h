/**
 * water_ripple_params.h: 물 잔물결 층의 격자 크기와 원천 상한. 시뮬레이션 컴퓨트(water/water_ripple_simulate.hlsl)와 C++ WaterRippleRenderer 가 같은 글을 읽는다. 파동 식은 water_ripple_math.hlsli 다.
 */

#ifndef SW_ENGINE_WATER_RIPPLE_PARAMS_H
#define SW_ENGINE_WATER_RIPPLE_PARAMS_H

// 격자 한 변의 텍셀 수(상태 버퍼 · 출력 텍스처). 컴퓨트의 스레드 그룹(8 x 8)의 배수다.
#define SW_WATER_RIPPLE_SIZE 256u
// 한 걸음에 받는 원천의 상한(원천 버퍼는 원천마다 원소 둘).
#define SW_WATER_RIPPLE_SOURCE_CAPACITY 16u

#endif // SW_ENGINE_WATER_RIPPLE_PARAMS_H
