/**
 * sky_atmosphere.hlsli — 대기 산란(sky.hlsl, C++ SkyAtmosphere · SkyAtmosphereTables)의 구간 수 · LUT 크기 · 매질 상수 정본.
 *
 * sky.hlsl 과 Source/Engine/World/Environment/Sky/SkyGradient.h 가 같은 파일을 include 한다. SkyGradient.h 는 게임 코드(SkyComponent)까지 퍼지는데,
 * 게임 층은 Engine/Rendering/Graphics/Shader(ShaderBindingSlots.h)를 볼 수 없어 binding_slots.hlsli 와 떼어 둔다. Content/engine/resource/shaders 는 Engine 의 PUBLIC include 경로라 어느 층이든 읽는다.
 * 규칙은 binding_slots.hlsli 와 같다. #define 과 주석만 두고, 값은 숫자 리터럴(`u` · `f` 접미)만 쓴다.
 */

#ifndef SW_ENGINE_SKYATMOSPHERE_HLSLI
#define SW_ENGINE_SKYATMOSPHERE_HLSLI

// 적분 구간 수
#define SW_SKY_TRANSMITTANCE_STEP_COUNT           40u // 전달률 LUT 텍셀 하나
#define SW_SKY_MULTI_SCATTERING_STEP_COUNT        20u // 다중 산란 LUT 방향 하나
#define SW_SKY_MULTI_SCATTERING_SQRT_SAMPLE_COUNT 8u  // 다중 산란 구 표본은 이 수의 제곱
#define SW_SKY_VIEW_STEP_COUNT                    30u // 하늘 보기 시선 하나

// LUT 크기(텍셀). 파이프라인 첨부 SkyTransmittanceLut · SkyMultiScatteringLut 과 같다
#define SW_SKY_TRANSMITTANCE_LUT_WIDTH   256u
#define SW_SKY_TRANSMITTANCE_LUT_HEIGHT  64u
#define SW_SKY_MULTI_SCATTERING_LUT_SIZE 32u

// 매질(거리 km)
#define SW_SKY_RAYLEIGH_SCALE_HEIGHT_KM  8.0f
#define SW_SKY_MIE_EXTINCTION_RATIO      1.1f
#define SW_SKY_OZONE_ABSORPTION_R_PER_KM 0.000650f // Hillaire 2020 표 1, 분포가 1 인 높이의 값
#define SW_SKY_OZONE_ABSORPTION_G_PER_KM 0.001881f
#define SW_SKY_OZONE_ABSORPTION_B_PER_KM 0.000085f
#define SW_SKY_OZONE_CENTER_KM           25.0f
#define SW_SKY_OZONE_HALF_WIDTH_KM       15.0f
#define SW_SKY_MIN_EXTINCTION_PER_KM     1.0e-6f // 이보다 작은 소멸은 구간 적분을 S · 길이로 센다(1 − T 가 float 자리 수를 잃는다)

#endif // SW_ENGINE_SKYATMOSPHERE_HLSLI
