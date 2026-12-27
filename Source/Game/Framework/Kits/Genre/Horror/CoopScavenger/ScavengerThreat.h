/**
 * @file ScavengerThreat.h
 * @brief 위성 위의 괴물 하나와 그것이 듣는 소리입니다. 괴물 종류(`ScavengerThreatDef`)마다 승무원을 찾는 방법이 다르다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ScavengerCatalog;
    class ScavengerExpedition;

    struct ScavengerThreatDef;

    /** @brief 걸음 · 말 · 삽질이 낸 소리 하나입니다. */
    REFLECT()
    struct SW_KIT_API ScavengerNoise
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _areaID{};
        PROPERTY()
        Countdown _remaining{};
        PROPERTY( Min = 0 )
        int32 _reach{ 0 }; ///< 들리는 칸 수
    };

    /** @brief 위성 위의 위협 하나입니다. 원정의 스폰 감독이 낸 번호로 묶입니다. */
    REFLECT()
    struct SW_KIT_API ScavengerThreat
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _areaID{};
        PROPERTY()
        hashed_string _entryID{}; ///< 위협 표 항목 id = 괴물 종류 id
        PROPERTY()
        uint32 _spawnID{ 0 };
        PROPERTY()
        Countdown _stepRemaining{};
        PROPERTY()
        Countdown _lifeRemaining{};
        PROPERTY( Min = 0 )
        int32 _health{ 0 }; ///< 삽을 더 맞을 수 있는 수(죽지 않는 종류는 0)
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bIndoor{ SW_FALSE };

        /**
         * @brief 이번 걸음에 갈 곳입니다. 서 있으면 지금 자리입니다. 우주선에는 들지 않고, 실내 위협은 바깥으로, 실외 위협은 실내로 나가지 않습니다.
         * @param movingMask 걷는 중인 승무원의 비트(시야로 찾는 괴물이 본다)
         */
        hashed_string computeNextArea( const ScavengerThreatDef& def, const ScavengerExpedition& expedition, const vector<ScavengerNoise>& listNoise, uint32 movingMask ) const;
        /** @brief 누가 보고 있어 멈췄으면 true 입니다(보면 멈추는 종류만). 멈춘 괴물은 걷지도 해치지도 않는다. */
        bool isFrozen( const ScavengerThreatDef& def, const ScavengerExpedition& expedition ) const;
        /**
         * @brief 같은 곳의 산 승무원 @p player 를 해칠 수 있으면 true 입니다. 그 종류가 알아챈 사람만이다 — 시야는 불을 켰거나 걷는 사람, 청각은 그 곳에 남은 소리.
         * @param movingMask 걷는 중인 승무원의 비트
         */
        bool canDamage( const ScavengerThreatDef& def, const ScavengerExpedition& expedition, const vector<ScavengerNoise>& listNoise, uint32 movingMask, int32 player ) const;
        /**
         * @brief @p areaID 의 죽을 수 있는 첫 괴물을 삽으로 칩니다. 맞은 괴물은 걸음이 처음으로 돌아갑니다.
         * @return 맞은 괴물이 있으면 true 입니다. 죽었으면 @p outKilled 에 담고 목록에서 뺍니다(감독에 알리는 일은 부르는 쪽).
         */
        [[nodiscard]] static bool strike( vector<ScavengerThreat>& listThreat, const ScavengerCatalog& catalog, const hashed_string& areaID, optional<ScavengerThreat>& outKilled );
    };
} // namespace sw
