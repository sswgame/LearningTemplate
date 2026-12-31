/**
 * @file StrangerBond.h
 * @brief 말 없이 낯선 사람 한 명과 동행하는 규칙입니다(Journey). 이름 · 글은 없고 신호(`ping`)와 몸 가까움만 있습니다.
 * @details 가까이 있으면 서로의 날개 에너지가 차고, 신호를 보내면 곁의 상대가 바로 조금 더 찹니다. 상대는 한 번에 하나뿐입니다.
 *          짝(`findPartner`)은 `_pairRange` 안의 후보 가운데 가장 가까운 사람입니다. 접속자 여럿의 짝은 `StrangerPairSet` 이 맺고, 온라인에서는 게임 서버가 접속자의 몸 자리를 후보로 넣습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 동행의 규칙입니다. 거리는 m, 에너지는 0 ~ `_energyMax` 입니다. */
    REFLECT()
    struct SW_GAME_API StrangerBondRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _pairRange{ 30.0f };
        PROPERTY( Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _warmRange{ 3.0f };
        PROPERTY( Min = 0.0 )
        float32 _energyMax{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _warmPerSecond{ 20.0f };
        PROPERTY( Min = 0.0 )
        float32 _pingBonus{ 10.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _pingCooldown{ Duration::fromSeconds( 1 ) }; ///< `StrangerPairSet` 이 한 사람의 신호를 다시 받기까지 걸리는 시간 — 연타로 상대 에너지를 채우지 못한다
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

    /** @brief 짝을 맺을 수 있는 사람 하나입니다. `_id` 는 호출하는 쪽의 번호(서버는 연결 번호)입니다. */
    struct StrangerCandidate
    {
        float3 _position{};
        int32  _id{ 0 };
    };

    /** @brief 한 사람이 보는 동행입니다. 에너지는 정수로 자른 값이고, 상대의 번호 · 이름은 담지 않습니다(익명). */
    REFLECT()
    struct StrangerPartnerView
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Max = 1000000 )
        int32 _myEnergy{ 0 };
        PROPERTY( Min = 0, Max = 1000000 )
        int32 _partnerEnergy{ 0 };
        PROPERTY( Min = 0, Max = 1000000 )
        int32 _pingCount{ 0 };
        PROPERTY()
        bool _bPaired{ false };

        bool operator==( const StrangerPartnerView& other ) const
        {
            return _myEnergy == other._myEnergy && _partnerEnergy == other._partnerEnergy && _pingCount == other._pingCount && _bPaired == other._bPaired;
        }
    };

    /**
     * @class StrangerPairSet
     * @brief 후보 여럿을 둘씩 맺습니다. 짝은 상대가 후보에서 빠지거나 `_pairRange` 밖으로 나가면 에너지와 함께 사라집니다.
     */
    class SW_GAME_API StrangerPairSet
    {
    public:
        /** @brief 짝을 정리하고, 짝 없는 후보를 가장 가까운 짝 없는 후보와 맺고, 에너지를 채웁니다. */
        void update( const StrangerBondRules& rules, const vector<StrangerCandidate>& listCandidate, GameSeconds frameTime );
        /** @brief @p id 가 짝에게 신호를 냅니다. 짝이 없거나 `_pingCooldown` 이 지나지 않았으면 false 입니다. */
        [[nodiscard]] bool  ping( const StrangerBondRules& rules, int32 id );
        StrangerPartnerView describe( int32 id ) const;

    private:
        struct Pair
        {
            StrangerBond _bond{};
            float32      _distance{ 0.0f };
            float32      _firstPingWait{ 0.0f };
            float32      _secondPingWait{ 0.0f };
            int32        _first{ 0 };  ///< `_bond` 의 0 번
            int32        _second{ 0 }; ///< `_bond` 의 1 번
        };

        const Pair* findPair( int32 id ) const;

    private:
        vector<Pair> _listPair{};
    };
} // namespace sw
