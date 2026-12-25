/**
 * @file MaterialGlobals.h
 * @brief 모든 머티리얼 셰이더가 함께 읽는 값입니다(FrameCB `g_MaterialGlobal*` — 언리얼 Material Parameter Collection 의 유니폼 버퍼, 유니티 `Shader.SetGlobalVector` 자리).
 * @details 머티리얼마다 같은 값을 자기 원소에 들고 있으면 값 하나가 바뀔 때 그 머티리얼 수 · 인스턴스 수만큼 사본을 다시 만들고 올린다(날씨 · 바람 시간이 그랬다).
 *          여기 있는 값은 패킷이 한 벌 실어 프레임 상수에 한 번 쓴다 — 바꾸는 비용이 머티리얼 수와 무관하다.
 *          값을 더하려면 이 구조체에 칸, `binding.hlsli` 에 같은 이름의 상수, `EngineConstant` 에 열거자 · `shaderslot::kEngineConstants` 에 이름과 Frame 버퍼 한 줄, 파일에서 오는 값이면 `MaterialGlobalSlot` 에 열거자를 더한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 파라미터 묶음(`*.matparams.xml`)의 값이 먹이는 전역 값입니다(`MaterialParameterCollectionEntryDef::_global`). */
    ENUM()
    enum class MaterialGlobalSlot : uint8
    {
        None,    ///< 전역이 아니다 — 머티리얼 프로퍼티가 이름으로 묶는다
        Weather, ///< `MaterialGlobals::_weather`
        Rain,    ///< `MaterialGlobals::_rain`
    };

    /** @struct MaterialGlobals @brief 한 프레임의 전역 머티리얼 값입니다(파일 머리말 참고). */
    struct MaterialGlobals
    {
        /** @brief 셰이더가 보는 식생을 눕히는 구의 수입니다(상수 `g_MaterialGlobalFoliageInfluencer0..3`). */
        static constexpr uint32 kFoliageInfluencerCount = 4;

        float4 _weather{};                                       ///< x 젖음(0..1), y 웅덩이(0..1), z 눈(0..1), w 설선 높이(m) — FrameCB `g_MaterialGlobalWeather`
        float4 _rain{};                                          ///< x 비 세기(0..1), yzw 0(예비) — FrameCB `g_MaterialGlobalRain`
        float4 _environment{};                                   ///< xyz 환경의 기준 시점(게임 카메라 위치), w 환경 시간(초, 바람). FrameCB `g_MaterialGlobalEnvironment`
        float4 _wind{};                                          ///< xy 바람이 부는 방향(xz 평면 단위 벡터), z 풍속(m/s), w 흔들림 세기(m). 씬에 `WindComponent` 가 없으면 0 — FrameCB `g_MaterialGlobalWind`
        float4 _arrFoliageInfluencer[kFoliageInfluencerCount]{}; ///< 시점에 가까운 식생을 눕히는 구(xyz 중심, w 반지름 — 0 이면 빈 칸, `FoliageInfluencerComponent::collectNearest`). FrameCB `g_MaterialGlobalFoliageInfluencer0..3`

        /**
         * @brief 지난번 그린 값 @p previous 와 이번 값 @p current 로 화면 속도가 쓸 지난 환경 시간을 고릅니다(FrameCB `g_PrevEnvironmentTime`).
         * @details 정점 변형(바람)의 지난 위치를 이 시간으로 다시 푼다(언리얼 WPO 머티리얼이 PrevFrameGameTime 으로 지난 변형을 푸는 자리). 처음 그리는 프레임(지난 시간 0)과
         *          시간이 뒤로 간 프레임(씬 교체)은 지난 자리가 없어 이번 시간을 돌려주고, 바람 속도는 0 이 된다(`g_PrevViewProj` 가 처음 · 컷 프레임에 이번 행렬인 것과 같다).
         */
        [[nodiscard]] static float32 selectPreviousEnvironmentTime( const MaterialGlobals& previous, const MaterialGlobals& current )
        {
            const float32 previousTime = previous._environment._w;
            const float32 currentTime  = current._environment._w;
            return ( 0.0f < previousTime && previousTime <= currentTime ) ? previousTime : currentTime;
        }
    };
} // namespace sw
