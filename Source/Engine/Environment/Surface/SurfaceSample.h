/**
 * @file Engine/Environment/Surface/SurfaceSample.h
 * @brief 공통 표면 질의입니다. 한 점 아래가 어떤 표면인지(종류 · 젖음 · 법선 · 표면 속도)를 형식(콜라이더 · 지형 레이어 · 물)과 상관없이 한 모양으로 냅니다.
 * @details 발소리(`Footstep` 알림), 발자국(`SurfaceFootprintSubsystem`), 디딘 표면의 이동 계수(`GroundSurfaceComponent`), 진단 명령(`surface.probe`)이 모두 이 질의 하나를 쓴다.
 *          형식별 데이터를 한 포맷으로 합치지 않고, 각 형식이 물리 재질 이름 하나를 내는 어댑터다(`SurfaceKindTable.h` 머리말).
 *          - 물: 맞은 점이 물(`WaterBodyComponent`)의 수면 아래면 그 물이 적은 종류(`getSurfaceKind` — 용암 호수), 비면 표의 물 종류다. 깊이도 함께 낸다.
 *          - 지형 레이어: 맞은 바디가 지형의 오브젝트면 그 점의 레이어 가중치(`TerrainComponent::computeLayerWeightsAt`)에서 가장 무거운 레이어가 재질을 적었으면 그 재질이다.
 *          - 콜라이더: 그 밖에는 맞은 셰이프의 물리 재질이다. 이름이 빈 셰이프는 물리 설정의 `_defaultMaterial` 이다(물리 씬이 만드는 규칙과 같다).
 *          - 젖음: 열린 땅의 젖음(표의 `readGroundWetness` — 지면 머티리얼이 젖는 날씨 값)과 지형 레이어의 늘 젖음(`TerrainLayer::_wetness`) 중 큰 쪽, 물속이면 1 이다
 *            (`terrain.hlsl` 의 `max( weather.x, layerWet )` 와 같은 식). 발걸음 반응이 이 값으로 마른 · 젖은 줄을 고른다(`SurfaceKindDef::findReaction`).
 *          읽기만 하고 아무것도 바꾸지 않는다 — 발걸음마다 높이장이나 충돌 형상을 다시 만들지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CharacterRayHit;
    struct SurfaceKindDef;
    struct SurfaceKindTable;

    class GameObjectManager;

    /** @brief 표면 종류를 정한 형식입니다(진단 표시용 — 이름은 `getEnumName`). */
    ENUM()
    enum class SurfaceSource : uint8
    {
        Collider = 0, ///< 맞은 셰이프의 물리 재질
        TerrainLayer, ///< 지형의 가장 무거운 레이어가 적은 물리 재질
        Water         ///< 물속(표의 물 종류)
    };

    /** @brief 표면 질의 한 번의 결과입니다. */
    struct SW_API SurfaceSample
    {
        /** @brief 지형 레이어가 아닐 때의 `_terrainLayer` 입니다. */
        static constexpr uint8 kNoTerrainLayer = 0xFF;

        shared_ptr<const SurfaceKindDef> _pKind{};            ///< 표면 종류(질의가 성공하면 늘 있다). 표를 함께 쥔다 — 표는 약한 캐시라 날 포인터면 질의가 끝난 뒤 풀린 표를 가리켰다
        hashed_string                    _material{};         ///< 종류를 고른 이름(물리 재질 · 물 종류)
        float3                           _point{};            ///< 맞은 점(물이면 바닥의 점)
        float3                           _normal{};           ///< 맞은 면의 법선
        float3                           _surfaceVelocity{};  ///< 맞은 바디의 선속도(정적이면 0) — 지지체가 실어 나르는 속도
        uint64                           _objectID{ 0 };      ///< 맞은 오브젝트(없으면 0)
        float32                          _waterDepth{ 0.0f }; ///< 바닥 점에서 수면까지의 깊이(물이 아니면 0)
        float32                          _wetness{ 0.0f };    ///< 그 자리 땅의 젖음(0..1, 물속이면 1)
        uint8                            _terrainLayer{ kNoTerrainLayer };
        SurfaceSource                    _source{ SurfaceSource::Collider };

        // 표면 질의 도우미입니다(전부 static, 게임 스레드에서 부른다 — 물리 씬 질의).
        /**
         * @brief @p from → @p to 로 광선을 쏘아(오브젝트 @p ignoreObjectID 의 바디는 건너뜀) 맞은 표면을 고릅니다.
         * @return 맞은 것이 없거나 맞은 재질의 종류가 표에 없으면 false 입니다(후자는 이름마다 한 번 오류를 남긴다 — 다른 종류로 대신하지 않는다).
         */
        [[nodiscard]] static bool sampleBelow( GameObjectManager& manager, const shared_ptr<const SurfaceKindTable>& pTable, const float3& from, const float3& to, uint64 ignoreObjectID, bool bIs2D,
                                               SurfaceSample& outSample );
        /** @brief 이미 맞은 것(@p hit)의 표면을 고릅니다. 실패 규칙은 `sampleBelow` 와 같습니다. */
        [[nodiscard]] static bool resolveHit( GameObjectManager& manager, const shared_ptr<const SurfaceKindTable>& pTable, const CharacterRayHit& hit, SurfaceSample& outSample );
        /**
         * @brief 셰이프의 물리 재질 이름 @p material 을 표면 종류 이름으로 바꿉니다. 셰이프가 이름을 적지 않았으면(비면) 물리 설정의 `_defaultMaterial` 이다(물리 씬이 셰이프를 만드는 규칙).
         * @details 광선(`resolveHit`)과 접촉 사건(지역 접촉 · 강체 반응)이 이 한 규칙으로 표면을 고른다. 설정이 없으면 빈 이름이다.
         */
        [[nodiscard]] static hashed_string resolveMaterialName( const GameObjectManager& manager, const hashed_string& material );
    };

} // namespace sw
