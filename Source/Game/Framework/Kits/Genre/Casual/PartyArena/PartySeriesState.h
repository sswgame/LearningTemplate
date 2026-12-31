/**
 * @file PartySeriesState.h
 * @brief 파티 라운드 시리즈 한 판의 진행입니다. 카탈로그(`PartyRoundSeries`)의 라운드를 차례로 돌리고, 라운드 순위로 점수표에 점수를 쌓아 먼저 N 점에 닿은 사람이 우승합니다.
 * @details 라운드 안에서 무슨 일이 있었는지는 모른다. 미니 게임이 라운드 점수(사람 순서)를 넘기면 순위를 매겨 순위 점수를 준다.
 *          같은 라운드 점수는 같은 순위이고 같은 순위 점수이다. 한 라운드에 여럿이 목표에 닿으면 총점이 가장 높은 한 명이 우승하고,
 *          그 총점도 같으면 아무도 우승하지 않고 다음 라운드로 간다(서든 데스). 점수표는 기반 `RoundSeries` 가 가지고, 이 클래스는 빌린 카탈로그와 이벤트를 가진다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyRoundSeries.h"
#include "Game/Framework/Runtime/Gameplay/Match/RoundSeries.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 라운드 시리즈에서 일어난 일을 알리는 이벤트입니다. */
    struct PartySeriesEvent
    {
        ENUM()
        enum class Type : uint8
        {
            RoundStarted = 0, ///< `_value` 는 라운드 번호(0부터)이다
            RoundRanked,      ///< `_player` 는 사람, `_value` 는 순위(1부터), `_points` 는 받은 순위 점수이다
        };
        hashed_string   _roundID{};
        optional<int32> _player{};
        int32           _value{ 0 };
        int32           _points{ 0 };
        Type            _type{ Type::RoundStarted };
    };

    /**
     * @class PartySeriesState
     * @brief 빌린 카탈로그로 연 시리즈 한 판입니다. 복사는 카탈로그 주소를 함께 옮긴다(카탈로그는 공유 캐시 · 디렉터의 `BoundAssetRef` 가 붙든다).
     */
    REFLECT( DevReflect )
    class SW_KIT_API PartySeriesState
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief @p catalog 를 빌려 2명 이상으로 점수표를 비우고 첫 라운드를 연 시리즈를 만듭니다. 라운드가 없거나 사람이 모자라면 빈 값입니다.
         * @details @p catalog 는 이 진행보다 오래 살아야 한다. 기본 생성자가 없고 만들기가 실패할 수 있어서 `make` 로만 만든다: 카탈로그 없는 시리즈가 형식으로 없으므로 메서드가 널을 검사하지 않는다(상태 읽기가 복사 · 이동 대입을 하므로 참조가 아닌 포인터로 든다).
         */
        [[nodiscard]] static optional<PartySeriesState> make( const PartyRoundSeries& catalog, int32 playerCount );
        /**
         * @brief 지금 라운드의 결과(사람 순서의 라운드 점수)를 받습니다. 순위 점수를 쌓고 우승 여부를 확인하며, 끝나지 않았으면 다음 라운드를 엽니다.
         * @return 받아들였으면 true 이다(사람 수가 다르거나 이미 끝났으면 false).
         */
        [[nodiscard]] bool reportRound( const vector<int32>& listRoundScore );

        /**
         * @brief 점수표(총점 · 라운드 번호 · 우승자 · 단계)를 씁니다. 카탈로그는 저장하지 않고, 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 같은 카탈로그로 `make` 한 시리즈에 읽으며, 사람 수가 다르거나 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief 지금 라운드입니다(`make` 가 라운드가 있는 카탈로그만 받는다). */
        const PartyRoundDef& getCurrentRound() const;
        int32                getRoundNumber() const { return _series.getRoundIndex(); }
        int32                getTotal( int32 player ) const { return _series.getTotal( player ); }
        int32                getWinner() const { return _series.getWinner(); }
        bool                 isFinished() const { return _series.isFinished(); }
        int32                getPlayerCount() const { return _series.getParticipantCount(); }
        /** @brief 카탈로그의 우승 점수입니다. */
        int32 getWinScore() const { return _pCatalog->getWinScore(); }
        void  pollEvents( vector<PartySeriesEvent>& outListEvent );

    private:
        explicit PartySeriesState( const PartyRoundSeries& catalog );

        void pushEvent( PartySeriesEvent::Type type, optional<int32> player, int32 value, int32 points );

    private:
        const PartyRoundSeries*              _pCatalog; ///< 만들 때 빌린 정의
        RoundSeries                          _series;
        NotificationBuffer<PartySeriesEvent> _eventBuffer;
    };
} // namespace sw
