/**
 * @file FightingMatchSetup.h
 * @brief 대전 전 준비입니다. 무대(맵) 투표와 캐릭터 밴픽을 차례로 열고, 정한 무대 · 캐릭터로 대전을 엽니다.
 * @details 무대 투표는 배틀필드의 맵 투표를 빌린 것이다. 양쪽이 하나씩 금지하고 하나씩 투표해 두 표 중 하나를 씨앗 난수로 고른다.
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

    /** @brief 대전 준비의 상태입니다. `start` 로 열고 `isActive` 인 동안 `submit` · `update` 로 진행합니다. */
    class SW_KIT_API FightingMatchSetup
    {
    public:
        static constexpr int32 kTeamCount = 2;

        hashed_string _pickedStage{};             ///< 투표로 정한 무대. 비어 있으면 씬의 규칙
        hashed_string _arrPickedID[kTeamCount]{}; ///< 밴픽으로 고른 캐릭터. 비어 있으면 씬의 캐릭터

        /**
         * @brief 처음부터 엽니다. 차례 글이 비면 그 단계는 없고, 차례 글이 틀렸거나 후보가 모자라면 오류를 남기고 false 입니다.
         * @param catalog 판이 열린 동안 살아 있어야 한다(대전을 열 때 정의를 다시 찾는다).
         */
        [[nodiscard]] bool start( const FighterCatalog& catalog, const FightingRules& rules, const hashed_string& defaultPlayer, const hashed_string& defaultOpponent,
                                  const string& stageTurns, const string& fighterTurns, Duration turnDuration, uint32 seed );
        /** @brief 지금 고른 무대 · 캐릭터로 대전을 새로 엽니다(고르기 전이면 씬의 캐릭터와 규칙). 없거나 규칙이 범위 밖이면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool initializeMatch( FightingMatch& outMatch ) const;
        /** @brief 무대 투표 · 밴픽을 그만두고 고른 것을 버립니다. */
        void cancel();
        /** @brief 훈련 규칙(`FightingRules::_bTraining`)을 켜거나 끕니다. 다음 `initializeMatch` 가 여는 대전부터 쓰입니다. `start` 는 씬의 규칙으로 되돌립니다. */
        void setTraining( bool bTraining ) { _rules._bTraining = bTraining ? SW_TRUE : SW_FALSE; }
        bool isTraining() const { return _rules._bTraining == SW_TRUE; }

        bool isActive() const { return _stageDraft.has_value() || _fighterDraft.has_value(); }
        bool isStagePhase() const { return _stageDraft.has_value(); }
        /** @brief 지금 열린 단계입니다. 준비가 끝났으면 nullptr 입니다. */
        const DraftState* findDraft() const;
        /** @brief 지금 단계의 후보 id 입니다. */
        const vector<hashed_string>& getChoices() const { return _stageDraft.has_value() ? _listStageID : _listFighterID; }
        /** @brief 지금 차례에 @p team 이 @p choice 를 금지하거나 고를 수 있으면 true 입니다. */
        bool        isAvailable( int32 team, const hashed_string& choice ) const;
        DraftResult submit( int32 team, const hashed_string& choice );
        /** @brief 시간을 흘리고 끝난 단계를 다음으로 넘깁니다. 이 호출로 준비가 끝났으면 true 입니다. */
        bool update( float32 deltaSeconds );

    private:
        const FighterCatalog* _pCatalog{ nullptr };
        FightingRules         _rules{};
        hashed_string         _arrDefaultID[kTeamCount]{};
        optional<DraftState>  _stageDraft{};
        optional<DraftState>  _fighterDraft{};
        vector<hashed_string> _listStageID{};
        vector<hashed_string> _listFighterID{};
        uint32                _seed{ 1 };
    };
} // namespace sw
