#include "pch.h"

#include "Dev/Engine/Data/Reflection/DevEntryExtension.h"
#include "Dev/Engine/Data/Reflection/PrivateField.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/CardBattleGameModeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCardBattleField{};
        template <>
        constexpr PrivateField<&CardBattleGameModeComponent::_battle> kCardBattleField<struct Battle>{};
    } // namespace

    /**
     * @struct CardBattleGameModeDevEntries
     * @brief `CardBattleGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CardBattleGameModeDevEntries final : DevEntryExtension<CardBattleGameModeDevEntries, CardBattleGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 카탈로그의 카드 한 장을 손에 쥐여 줍니다(`CardBattle::addCardToHand`). 명령을 받지 않는 때면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cardbattle.givehand", Tooltip = "Put one catalog card into the hand" )
        bool giveCard( const hashed_string& cardID )
        {
            return ReflectedMethod<bool()>::call( getTarget(), "isAwaitingCommand" ) && ReflectedMethod<CardBattle&()>::call( getTarget(), "requireBattle" ).addCardToHand( cardID );
        }
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다(전투가 아직 없다). */
        FUNCTION( Watch = "CardBattle.Phase", Tooltip = "MatchResult name of the deck battle" )
        optional<MatchResult> findPhase() const { return getBattle().transform( &CardBattle::getPhase ); }
        FUNCTION( Watch = "CardBattle.Turn", Tooltip = "Deck battle turn (1 = first)" )
        optional<int32> findTurn() const { return getBattle().transform( &CardBattle::getTurn ); }
        FUNCTION( Watch = "CardBattle.PlayerHP", Tooltip = "Player HP" )
        optional<int32> findPlayerHP() const { return getBattle().transform( &CardBattle::getPlayerHP ); }
        FUNCTION( Watch = "CardBattle.EnemyHP", Tooltip = "Enemy HP" )
        optional<int32> findEnemyHP() const { return getBattle().has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "getEnemyHP" ) } : nullopt; }
        FUNCTION( Watch = "CardBattle.HandCount", Tooltip = "Cards in hand" )
        optional<int32> findHandCount() const { return getBattle().transformWith( getTarget(), &CardBattleGameModeComponent::getHandCount ); }
        FUNCTION( Watch = "CardBattle.Energy", Tooltip = "Energy left this turn" )
        optional<int32> findEnergy() const { return getBattle().transform( &CardBattle::getEnergy ); }
        FUNCTION( Watch = "CardBattle.Block", Tooltip = "Player block left this turn" )
        optional<int32> findPlayerBlock() const { return getBattle().transform( &CardBattle::getPlayerBlock ); }
        FUNCTION( Watch = "CardBattle.DrawPile", Tooltip = "Cards in the draw pile" )
        optional<int32> findDrawPileCount() const { return getBattle().transformWith( *this, &CardBattleGameModeDevEntries::getDrawPileCount ); }
        FUNCTION( Watch = "CardBattle.ExhaustPile", Tooltip = "Cards exhausted in this battle" )
        optional<int32> findExhaustPileCount() const { return getBattle().transformWith( *this, &CardBattleGameModeDevEntries::getExhaustPileCount ); }

    private:
        const optional<CardBattle>& getBattle() const { return kCardBattleField<Battle>.read( getTarget() ); }
        int32                       getDrawPileCount() const { return ReflectedMethod<const CardBattle&()>::call( getTarget(), "requireBattle" ).getDrawPile().getCount(); }
        int32                       getExhaustPileCount() const { return ReflectedMethod<const CardBattle&()>::call( getTarget(), "requireBattle" ).getExhaustPile().getCount(); }
    };
} // namespace sw

#include "CardBattleGameModeDevEntries.cpp.gen.inl"
