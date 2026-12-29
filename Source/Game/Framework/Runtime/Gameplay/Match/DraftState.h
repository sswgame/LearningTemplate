/**
 * @file DraftState.h
 * @brief 대전 전 밴픽입니다. 팀이 정해진 차례로 금지하고 고르며, 차례마다 제한 시간이 있습니다(LoL 챔피언 선택, 대전 게임의 캐릭터 · 맵 밴).
 * @details 차례는 데이터(`"b0 b1 p0 p1 p1 p0"` — b 금지, p 고르기, 숫자 팀)다. 블라인드는 차례 없이 모든 팀이 한 제한 시간 안에 동시에 고르고
 *          끝날 때까지 상대의 고른 것이 보이지 않는다. 시간이 다 되면 금지는 건너뛰고 고르기는 남은 것 가운데 씨앗 난수로 정한다.
 *          판정은 이 객체 하나에서만 하므로(서버 정본) 클라이언트는 요청만 보낸다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 요청의 결과입니다. */
    ENUM()
    enum class DraftResult : uint8
    {
        Ok = 0,
        Finished, ///< 이미 끝났다
        NotYourTurn,
        Unknown,  ///< 후보에 없다
        Taken,    ///< 금지됐거나 이미 골랐다
        TeamFull, ///< 그 팀의 자리가 찼다(블라인드)
    };

    /** @brief 밴픽 한 번의 상태입니다. */
    class SW_GAME_API DraftState
    {
    public:
        /** @brief 차례 하나입니다. */
        struct Turn
        {
            int32 _team{ 0 };
            bool  _bBan{ false };
        };

        /** @brief 밴픽 규칙입니다. */
        struct SW_GAME_API Rules
        {
            vector<Turn> _listTurn{};                                  ///< 교차 방식의 차례. 블라인드는 비운다
            Duration     _turnDuration{ Duration::fromSeconds( 30 ) }; ///< 차례(블라인드는 전체) 제한 시간
            int32        _teamCount{ 2 };
            int32        _seatsPerTeam{ 1 };
            Duration     _swapDuration{}; ///< 고르기가 끝난 뒤 자리를 바꾸는 시간(LoL 확정 단계). 0 이면 고르자마자 끝난다
            bool         _bBlind{ false };

            /** @brief 빈칸으로 나눈 차례 글("b0 p1")을 읽습니다. 틀린 낱말이 있으면 false 이고 `_listTurn` 은 비어 있습니다. */
            [[nodiscard]] bool parseTurns( string_view text );
        };

        static constexpr int32 kNoSeat = -1;

        /**
         * @brief 후보 @p listPool 로 처음부터 시작합니다. 차례의 고르기 수가 팀마다 자리 수와 같지 않거나 후보가 모자라면 false 입니다.
         * @details 블라인드는 팀끼리 같은 것을 고를 수 있어 후보가 자리 수만큼이면 된다.
         */
        [[nodiscard]] bool start( const Rules& rules, const vector<hashed_string>& listPool, uint32 seed );
        /** @brief 팀 @p team 이 @p choice 를 금지하거나 고릅니다(지금 차례의 뜻을 따른다). */
        DraftResult submit( int32 team, const hashed_string& choice );
        /** @brief 시간을 흘립니다. 제한 시간이 지나면 지금 차례(블라인드는 남은 자리 전부)를 대신 정합니다. */
        void update( float32 deltaSeconds );
        /** @brief 같은 팀의 두 자리를 바꿉니다. 고른 자리끼리만 바꿉니다. */
        [[nodiscard]] bool swapSeats( int32 team, int32 seatA, int32 seatB );

        /** @brief 금지 · 고르기가 모두 끝났으면 true 입니다. 자리 바꾸기 시간이 남아 있을 수 있다. */
        bool isPicked() const;
        /** @brief 고르기와 자리 바꾸기 시간이 모두 끝났으면 true 입니다. */
        bool isFinished() const { return isPicked() && _swapRemaining <= Duration::zero(); }
        /** @brief 지금 차례입니다. 블라인드이거나 고르기가 끝났으면 nullptr 입니다. */
        const Turn* findTurn() const;
        /**
         * @brief 지금 차례를 가진 팀 안 자리입니다. 차례가 없으면 `kNoSeat` 입니다.
         * @details 고르기는 고른 순서가 자리 순서고, 금지는 팀의 금지 차례를 자리가 돌아가며 맡습니다(LoL 의 개인 차례). 봇이 사람 차례를 대신하지 않게 게임이 이 자리만 받습니다.
         */
        int32 findTurnSeat() const;
        int32 getTurnIndex() const { return _turnIndex; }
        /** @brief 지금 차례(블라인드는 전체)의 남은 시간입니다. 고르기가 끝났으면 자리 바꾸기의 남은 시간입니다. */
        float32                      getRemainingSeconds() const { return ( isPicked() ? _swapRemaining : _remaining ).toSecondsFloat32(); }
        const vector<hashed_string>& getBans() const { return _listBan; }
        /** @brief 팀 @p team 의 자리 @p seat 이 고른 것입니다. 아직이거나 블라인드에서 남의 팀이 보려 하면 비어 있습니다. */
        hashed_string findPick( int32 viewerTeam, int32 team, int32 seat ) const;
        /** @brief @p choice 가 지금 팀 @p team 이 고르거나 금지할 수 있는 것이면 true 입니다. */
        bool isAvailable( int32 team, const hashed_string& choice ) const;

    private:
        bool  isPoolMember( const hashed_string& choice ) const;
        int32 countFilledSeats( int32 team ) const;
        void  addPick( int32 team, const hashed_string& choice );
        /** @brief 남은 것 가운데 하나를 난수로 고릅니다. 없으면 빈 이름입니다. */
        hashed_string chooseRandom( int32 team );
        void          advanceTurn();

    private:
        Rules                         _rules{};
        vector<hashed_string>         _listPool{};
        vector<hashed_string>         _listBan{};
        vector<vector<hashed_string>> _listTeamPick{}; ///< 팀 → 자리(빈 이름은 아직)
        DeterministicRandom32         _random{};
        Duration                      _remaining{};
        Duration                      _swapRemaining{};
        int32                         _turnIndex{ 0 };
    };
} // namespace sw
