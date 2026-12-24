/**
 * @file StrangerBond.h
 * @brief 말 없이 낯선 사람 한 명과 동행하는 규칙입니다(Journey). 이름 · 글은 없고 신호(`ping`)와 몸 가까움만 있습니다.
 * @details 가까이 있으면 서로의 날개 에너지가 차고, 신호를 보내면 곁의 상대가 바로 조금 더 찹니다. 상대는 한 번에 하나뿐입니다.
 *          짝을 고르는 것(`findPartner`)은 같은 구역의 혼자인 사람 가운데 가장 가까운 사람이며, 온라인에서는 서버가 부릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 동행의 규칙입니다. 거리는 m, 에너지는 0 ~ `_energyMax` 입니다. */
    REFLECT()
    struct SW_GAME_API StrangerBondRules
    {
        REFLECT_BODY();

        PROPERTY( Name = "pairRange", Min = 0.0, Units = m )
        float32 _pairRange{ 30.0f };
        PROPERTY( Name = "warmRange", Min = 0.0, Units = m )
        float32 _warmRange{ 3.0f };
        PROPERTY( Name = "energyMax", Min = 0.0 )
        float32 _energyMax{ 100.0f };
        PROPERTY( Name = "warmPerSecond", Min = 0.0 )
        float32 _warmPerSecond{ 20.0f };
        PROPERTY( Name = "pingBonus", Min = 0.0 )
        float32 _pingBonus{ 10.0f };
    };

    /** @brief 두 사람의 에너지와 신호 수입니다. 0 번이 나, 1 번이 낯선 사람입니다. */
    REFLECT()
    class SW_GAME_API StrangerBond
    {
    public:
        REFLECT_BODY();

        /** @brief @p position 에서 `_pairRange` 안의 가장 가까운 후보 번호입니다. 없으면 비어 있습니다. */
        static optional<int32> findPartner( const StrangerBondRules& rules, const float3& position, const vector<float3>& listCandidate );

        /** @brief 가까우면 두 사람의 에너지를 채웁니다. */
        void update( const StrangerBondRules& rules, float32 distance, GameSeconds frameTime );
        /** @brief @p sender(0 · 1)가 신호를 냅니다. `_warmRange` 안이면 상대가 바로 찹니다. */
        void ping( const StrangerBondRules& rules, int32 sender, float32 distance );
        /** @brief @p who 의 에너지를 @p amount 만큼 씁니다. 모자라면 false 입니다. */
        [[nodiscard]] bool trySpend( int32 who, float32 amount );

        float32 getEnergy( int32 who ) const { return who == 0 ? _myEnergy : _strangerEnergy; }
        int32   getPingCount() const { return _pingCount; }

    private:
        static void addEnergy( float32& energy, const StrangerBondRules& rules, float32 amount );

    private:
        PROPERTY( RuntimeState, Min = 0 )
        float32 _myEnergy{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _strangerEnergy{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _pingCount{ 0 };
    };
} // namespace sw
