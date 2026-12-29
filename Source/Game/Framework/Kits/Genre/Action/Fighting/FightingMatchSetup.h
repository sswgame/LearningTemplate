/**
 * @file FightingMatchSetup.h
 * @brief 대전 전 준비입니다. 무대(맵) 투표 · 캐릭터 밴픽 · 시작 스타일 고르기를 차례로 열고, 정한 것으로 대전을 엽니다.
 * @details 무대 투표는 배틀필드의 맵 투표를 빌린 것이다. 양쪽이 하나씩 금지하고 하나씩 투표해 두 표 중 하나를 씨앗 난수로 고른다.
 *          스타일 고르기는 스타일이 둘 이상인 쪽만 플레이어부터 한 차례씩이고, 후보는 그 캐릭터의 스타일이다(차례 팀은 `findTurnTeam`).
 *          값 형식이라 롤백 세션이 그대로 복사해 되감는다(디렉터와 롤백 넷 세션이 같은 객체를 쓴다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FightingMatch.h"
#include "Game/Framework/Runtime/Gameplay/Match/DraftState.h"

namespace sw
{
    class FighterCatalog;
    struct FighterDef;

    /** @brief 대전 준비의 상태입니다. `start` 로 열고 `isActive` 인 동안 `submit` · `update` 로 진행합니다. */
    class SW_KIT_API FightingMatchSetup
    {
    public:
        static constexpr int32 kTeamCount = 2;

        hashed_string _pickedStage{};                ///< 투표로 정한 무대. 비어 있으면 씬의 규칙
        hashed_string _arrPickedID[kTeamCount]{};    ///< 밴픽으로 고른 캐릭터. 비어 있으면 씬의 캐릭터
        hashed_string _arrPickedStyle[kTeamCount]{}; ///< 고른 시작 스타일(장비 id). 비어 있으면 캐릭터의 첫 스타일

        /**
         * @brief 처음부터 엽니다. 차례 글이 비면 그 단계는 없고, 차례 글이 틀렸거나 후보가 모자라면 오류를 남기고 false 입니다.
         * @param catalog 판이 열린 동안 살아 있어야 한다(대전을 열 때 정의를 다시 찾는다).
         */
        [[nodiscard]] bool start( const FighterCatalog& catalog, const FightingRules& rules, const hashed_string& defaultPlayer, const hashed_string& defaultOpponent,
                                  const string& stageTurns, const string& fighterTurns, Duration turnDuration, uint32 seed );
        /** @brief 지금 고른 무대 · 캐릭터 · 스타일로 대전을 새로 엽니다(고르기 전이면 씬의 캐릭터와 규칙). 없거나 규칙이 범위 밖이면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool initializeMatch( FightingMatch& outMatch ) const;
        /** @brief 무대 투표 · 밴픽 · 스타일 고르기를 그만두고 고른 것을 버립니다. */
        void cancel();
        /** @brief 훈련 규칙(`FightingRules::_bTraining`)을 켜거나 끕니다. 다음 `initializeMatch` 가 여는 대전부터 쓰입니다. `start` 는 씬의 규칙으로 되돌립니다. */
        void setTraining( bool bTraining ) { _rules._bTraining = bTraining ? SW_TRUE : SW_FALSE; }
        bool isTraining() const { return _rules._bTraining == SW_TRUE; }

        bool isActive() const { return _stageDraft.has_value() || _fighterDraft.has_value() || _styleDraft.has_value(); }
        bool isStagePhase() const { return _stageDraft.has_value(); }
        bool isStylePhase() const { return _styleDraft.has_value(); }
        /** @brief 지금 열린 단계입니다. 준비가 끝났으면 nullptr 입니다. */
        const DraftState* findDraft() const;
        /** @brief 지금 차례의 팀(0 플레이어, 1 상대)입니다. 차례가 없으면 비어 있습니다. */
        [[nodiscard]] optional<int32> findTurnTeam() const;
        /** @brief 단계와 차례를 함께 가르는 번호입니다(넷 대전이 고른 때의 차례와 견준다). 준비가 끝났으면 0 입니다. */
        int32 computeTurnKey() const;
        /** @brief 스타일 고르기 차례의 캐릭터가 가진 스타일 @p id 입니다. 없으면 nullptr 입니다. */
        const FighterWeaponDef* findStyle( const hashed_string& id ) const;
        /** @brief 지금 단계의 후보 id 입니다. */
        const vector<hashed_string>& getChoices() const;
        /** @brief 지금 차례에 @p team 이 @p choice 를 금지하거나 고를 수 있으면 true 입니다. */
        bool        isAvailable( int32 team, const hashed_string& choice ) const;
        DraftResult submit( int32 team, const hashed_string& choice );
        /**
         * @brief 시간을 흘리고 끝난 단계를 다음으로 넘깁니다.
         * @return 이 호출로 한 단계가 끝나 고른 것이 바뀌었으면 true 입니다. 부른 쪽은 `initializeMatch` 로 대전을 다시 연다 — 남은 단계가 있어도 판의 캐릭터가
         *         고른 것과 같아야 롤백이 되감은 상태 바이트를 읽는다. 준비가 끝났는지는 `isActive` 로 본다.
         */
        bool update( float32 deltaSeconds );

    private:
        /** @brief @p team 이 대전에 내는 캐릭터입니다(고른 것, 없으면 씬의 것). */
        const FighterDef* findFighter( int32 team ) const;
        /** @brief @p team 부터 스타일이 둘 이상인 첫 쪽의 고르기를 엽니다. 없으면 닫힌 채입니다. */
        void openStyleDraft( int32 team );

    private:
        const FighterCatalog* _pCatalog{ nullptr };
        FightingRules         _rules{};
        hashed_string         _arrDefaultID[kTeamCount]{};
        optional<DraftState>  _stageDraft{};
        optional<DraftState>  _fighterDraft{};
        optional<DraftState>  _styleDraft{}; ///< `_styleTeam` 한 쪽의 고르기(팀 하나짜리 차례표)
        vector<hashed_string> _listStageID{};
        vector<hashed_string> _listFighterID{};
        vector<hashed_string> _listStyleID{};
        Duration              _turnDuration{};
        int32                 _styleTeam{ 0 };
        uint32                _seed{ 1 };
    };
} // namespace sw
