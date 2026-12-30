/**
 * @file CardRun.h
 * @brief 덱 빌딩 로그라이트 한 판입니다. 갈림길 지도(`RunMap`)에서 노드를 고르고, 전투를 이기면 보상 카드를 덱에 넣고, 쉼터에서 회복하거나 카드를 덜고, 제단에서 각인을 합칩니다.
 * @details 슬레이 더 스파이어의 지도 · 보상 · 쉼터와 Inscryption 의 각인 옮기기를 작게 줄인 것이다. 제물 비용은 전투(`CardBattle`)가 맡는다.
 *          상태는 카탈로그를 빌리지 않고 id 만 들어 세이브 · 되감기가 그대로 싣는다. 부르는 쪽이 카탈로그를 넘긴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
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
    enum class CardRunPhase : uint8
    {
        Map = 0,  ///< 다음 노드를 고른다
        Battle,   ///< 전투 중(`makeBattle` 로 열고 `finishBattle` 로 닫는다)
        Reward,   ///< 보상 카드 하나를 고르거나 건너뛴다
        Rest,     ///< 회복하거나 카드 하나를 던다
        Altar,    ///< 카드 하나를 바쳐 그 효과를 다른 카드에 새긴다
        Finished, ///< 보스를 이겼거나 쓰러졌다
        Room,     ///< 자리에서 일어나 방을 뒤진다(카드판 밖 퍼즐)
        Count,
    };

    /** @brief 한 판의 상태와 규칙입니다. 명령은 그 단계가 아니면 false 를 돌려주고 아무것도 바꾸지 않습니다. */
    REFLECT( ReadValidate = validateRead )
    class SW_KIT_API CardRun
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kRewardChoiceCount = 3;  ///< 전투 뒤에 보여 주는 보상 장수
        static constexpr int32 kNoSlot            = -1; ///< 고른 자리가 없다(보상 건너뛰기 · 바칠 카드를 아직 고르지 않음)

        /** @brief 방의 뒤질 자리 하나입니다. */
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): 두 함수 칸은 기본값이 없어야 빠뜨린 줄이 컴파일 경고가 된다
        struct RoomSpot
        {
            bool ( CardRun::*_search )( const CardRunDef& def ); ///< 뒤진다. 아직 열리지 않으면 false 다
            string ( CardRun::*_makeLabel )() const;             ///< 화면에 보일 자리 이름
            bool _bInsideSafe{ false };                          ///< 금고를 연 뒤에만 있다
            bool _bEntersGenre{ false };                         ///< 뒤지면 다른 장르로 넘어간다
        };

        /** @brief 방의 자리들입니다. 멤버 하나가 자리 하나이고 선언 순서가 `Room` 단계의 자리 번호다(`StructRows`). 금고 안의 자리는 끝에 둔다. */
        struct RoomSpots
        {
            RoomSpot _clock{ &CardRun::turnClock, &CardRun::makeClockLabel };                         ///< 바늘을 한 시간씩 돌린다
            RoomSpot _painting{ &CardRun::lookAtPainting, &CardRun::makePaintingLabel };              ///< 시계가 가리켜야 할 시각이 적혀 있다
            RoomSpot _drawer{ &CardRun::openDrawer, &CardRun::makeDrawerLabel };                      ///< 시계가 맞으면 열려 열쇠를 준다
            RoomSpot _safe{ &CardRun::openSafe, &CardRun::makeSafeLabel };                            ///< 열쇠로 열면 판의 `secret` 카드를 덱에 넣는다
            RoomSpot _cartridge{ &CardRun::takeCartridge, &CardRun::makeCartridgeLabel, true, true }; ///< 금고에서 나온 게임 카트리지. 꽂으면 다른 장르로 넘어간다
        };

        /** @brief 판을 엽니다. 없는 판 · 덱이거나 지도를 긋지 못하면 오류를 남기고 빈 값입니다. */
        [[nodiscard]] static optional<CardRun> make( const CardBattleCatalog& catalog, const CatalogKey<CardRunDef>& runKey, uint32 seed );

        /** @brief 지금 갈 수 있는 노드입니다(지도 단계). */
        void collectChoices( vector<int32>& outListNode ) const { _map.collectChoices( outListNode ); }
        /** @brief 판 정의 @p def 의 노드 종류 @p type 로 가면 열리는 단계입니다(쉼터 · 제단 · 전투). */
        static CardRunPhase getNodePhase( const CardRunDef& def, const hashed_string& type );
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
        /** @brief 쉼터 · 제단을 아무것도 하지 않고 지나거나, 방에서 카드판으로 돌아와 앉습니다. */
        [[nodiscard]] bool leaveNode();
        /** @brief 지도 단계에서 일어나 방을 뒤집니다. 판에 `secret` 카드가 없으면 방이 없습니다. */
        [[nodiscard]] bool standUp( const CardBattleCatalog& catalog );
        /** @brief 방의 @p spot 을 뒤집니다. 아직 열리지 않는 자리면 false 입니다. */
        [[nodiscard]] bool      searchRoom( const CardBattleCatalog& catalog, const RoomSpot& spot );
        static const RoomSpots& getRoomSpots();
        /** @brief 자리 번호 @p slot 의 자리입니다. @p slot 은 `0..getRoomSpotCount()-1` 입니다. */
        static const RoomSpot& getRoomSpot( int32 slot );
        /** @brief 화면에 보일 @p spot 의 이름입니다. */
        string makeRoomSpotLabel( const RoomSpot& spot ) const { return ( this->*spot._makeLabel )(); }

        static constexpr int32 kClockHourCount = 4; ///< 시계의 눈금 수

        /** @brief 지금 뒤질 수 있는 자리 수입니다. 금고 안의 자리는 금고를 연 뒤에 든다. */
        int32 getRoomSpotCount() const;
        int32 getClockHour() const { return _clockHour; }
        int32 getPaintingHour() const { return _paintingHour; }
        /** @brief 카트리지를 꽂은 횟수입니다. 넘어갈 장르는 부르는 쪽이 이 수로 차례를 돌려 고릅니다. */
        int32 getCartridgeCount() const { return _cartridgeCount; }

        CardRunPhase getStep() const { return _step; }
        MatchResult  getResult() const { return _result; }
        int32        getPlayerHP() const { return _playerHP; }
        int32        getDeckSize() const { return static_cast<int32>( _listDeck.size() ); }
        int32        getImprintCount() const { return static_cast<int32>( _listImprint.size() ); }
        int32        getFloor() const;
        /** @brief 지금 노드의 열입니다(0 = 맨 왼쪽). 첫 노드를 고르기 전이면 -1 입니다. */
        int32                            getColumn() const;
        const hashed_string&             getRunID() const { return _runID; }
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

        // ---- 방의 자리(`RoomSpots`) ----
        bool   turnClock( const CardRunDef& def );
        bool   lookAtPainting( const CardRunDef& def );
        bool   openDrawer( const CardRunDef& def );
        bool   openSafe( const CardRunDef& def );
        bool   takeCartridge( const CardRunDef& def );
        string makeClockLabel() const;
        string makePaintingLabel() const;
        string makeDrawerLabel() const;
        string makeSafeLabel() const;
        string makeCartridgeLabel() const;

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
        CardRunPhase _step{ CardRunPhase::Finished };
        PROPERTY( RuntimeState )
        MatchResult _result{ MatchResult::Ongoing };
        PROPERTY( RuntimeState )
        bool _bSafeKey{ false };
        PROPERTY( RuntimeState )
        bool _bSafeOpened{ false };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _clockHour{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _paintingHour{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _cartridgeCount{ 0 };
    };
} // namespace sw
