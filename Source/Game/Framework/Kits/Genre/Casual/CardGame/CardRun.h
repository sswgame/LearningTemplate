/**
 * @file CardRun.h
 * @brief 덱 빌딩 로그라이트 한 판입니다. 갈림길 지도(`RunMap`)에서 노드를 고르고, 전투를 이기면 보상 카드를 덱에 넣고, 쉼터에서 회복하거나 카드를 덜고, 제단에서 각인을 합칩니다.
 * @details 슬레이 더 스파이어의 지도 · 보상 · 쉼터와 Inscryption 의 각인 옮기기를 작게 줄인 것이다. 제물 비용은 전투(`CardBattle`)가 맡는다.
 *          상태는 카탈로그를 빌리지 않고 id 만 들어 세이브 · 되감기가 그대로 싣는다. 부르는 쪽이 카탈로그를 넘긴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardBattle.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunMap.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 판이 지금 기다리는 일입니다. */
    ENUM()
    enum class CardRunStep : uint8
    {
        Map = 0, ///< 다음 노드를 고른다
        Battle,  ///< 전투 중(`makeBattle` 로 열고 `finishBattle` 로 닫는다)
        Reward,  ///< 보상 카드 하나를 고르거나 건너뛴다
        Rest,    ///< 회복하거나 카드 하나를 던다
        Altar,   ///< 카드 하나를 바쳐 그 효과를 다른 카드에 새긴다
        Finished ///< 보스를 이겼거나 쓰러졌다
    };

    /** @brief 한 판의 상태와 규칙입니다. 명령은 그 단계가 아니면 false 를 돌려주고 아무것도 바꾸지 않습니다. */
    REFLECT( ReadValidate = validateRead )
    class SW_KIT_API CardRun
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kRewardChoiceCount = 3;  ///< 전투 뒤에 보여 주는 보상 장수
        static constexpr int32 kNoSlot            = -1; ///< 고른 자리가 없다(보상 건너뛰기 · 바칠 카드를 아직 고르지 않음)

        /** @brief 판을 엽니다. 없는 판 · 덱이거나 지도를 긋지 못하면 오류를 남기고 빈 값입니다. */
        [[nodiscard]] static optional<CardRun> make( const CardBattleCatalog& catalog, const CatalogKey<CardRunDef>& runKey, uint32 seed );

        /** @brief 지금 갈 수 있는 노드입니다(지도 단계). */
        void collectChoices( vector<int32>& outListNode ) const { _map.collectChoices( outListNode ); }
        /** @brief 노드로 가서 그 종류의 단계를 엽니다. */
        [[nodiscard]] bool chooseNode( const CardBattleCatalog& catalog, int32 nodeIndex );
        /** @brief 이번 노드의 전투를 지금 덱 · 각인 · 체력으로 만듭니다(전투 단계). */
        [[nodiscard]] optional<CardBattle> makeBattle( const CardBattleCatalog& catalog, const CardBattleRules& settings ) const;
        /** @brief 끝난 전투를 받습니다. 지면 판이 끝나고, 보스를 이기면 판을 이기며, 그 밖에는 보상 단계입니다. */
        [[nodiscard]] bool finishBattle( const CardBattleCatalog& catalog, const CardBattle& battle );
        /** @brief 보상 가운데 @p rewardIndex 번째를 덱에 넣습니다. 음수면 건너뛴다. */
        [[nodiscard]] bool takeReward( int32 rewardIndex );
        /** @brief 쉼터에서 판의 `restHeal` 만큼 회복합니다(최대 체력까지). */
        [[nodiscard]] bool restHeal( const CardBattleCatalog& catalog );
        /** @brief 쉼터에서 덱의 @p deckIndex 번째 카드를 덜어냅니다. 마지막 한 장은 덜 수 없다. */
        [[nodiscard]] bool removeCard( int32 deckIndex );
        /** @brief 제단에서 @p donorIndex 카드를 바쳐 그 카드의 효과와 각인을 @p targetIndex 카드에 새깁니다. */
        [[nodiscard]] bool mergeImprint( const CardBattleCatalog& catalog, int32 donorIndex, int32 targetIndex );
        /** @brief 쉼터 · 제단을 아무것도 하지 않고 지납니다. */
        [[nodiscard]] bool leaveNode();

        CardRunStep                      getStep() const { return _step; }
        MatchResult                      getResult() const { return _result; }
        int32                            getPlayerHP() const { return _playerHP; }
        int32                            getDeckSize() const { return static_cast<int32>( _listDeck.size() ); }
        int32                            getImprintCount() const { return static_cast<int32>( _listImprint.size() ); }
        int32                            getFloor() const;
        const vector<hashed_string>&     getDeck() const { return _listDeck; }
        const vector<CardBattleImprint>& getImprints() const { return _listImprint; }
        const vector<hashed_string>&     getRewards() const { return _listReward; }
        const RunMap&                    getMap() const { return _map; }
        const hashed_string&             getEnemyID() const { return _enemyID; }

        /** @brief 지도 · 덱 · 각인 · 보상 · 단계 · 난수를 씁니다. 읽기가 거절되면 상태는 그대로입니다. */
        SW_DECLARE_STATE_IO();
        /** @brief 읽기 검사입니다(덱이 있고, 각인이 덱 안이다). */
        void validateRead( ValidationContext& context ) const;

    private:
        void removeDeckEntry( int32 deckIndex );
        void finish( MatchResult result );

    private:
        PROPERTY( RuntimeState )
        RunMap _map{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listDeck{};
        PROPERTY( RuntimeState )
        vector<CardBattleImprint> _listImprint{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listReward{};
        PROPERTY( RuntimeState )
        hashed_string _runID{};
        PROPERTY( RuntimeState )
        hashed_string _enemyID{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _playerHP{ 0 };
        PROPERTY( RuntimeState )
        CardRunStep _step{ CardRunStep::Finished };
        PROPERTY( RuntimeState )
        MatchResult _result{ MatchResult::Ongoing };
    };
} // namespace sw
