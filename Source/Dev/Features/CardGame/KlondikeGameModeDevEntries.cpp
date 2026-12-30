#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/KlondikeGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kKlondikeField{};
        template <>
        constexpr PrivateField<&KlondikeGameModeComponent::_game> kKlondikeField<struct Game>{};
    } // namespace

    /**
     * @struct KlondikeGameModeDevEntries
     * @brief `KlondikeGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct KlondikeGameModeDevEntries final : DevEntryExtension<KlondikeGameModeDevEntries, KlondikeGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "Klondike.Stock", Tooltip = "Cards left in the stock" )
        optional<int32> findStockCount() const
        {
            return getGame().transform( []( const KlondikeGame& game )
            { return game.getState()._stock.getCount(); } );
        }
        FUNCTION( Watch = "Klondike.Waste", Tooltip = "Cards in the waste" )
        optional<int32> findWasteCount() const
        {
            return getGame().transform( []( const KlondikeGame& game )
            { return game.getState()._waste.getCount(); } );
        }
        FUNCTION( Watch = "Klondike.Foundation", Tooltip = "Cards on the four foundations (52 wins)" )
        optional<int32> findFoundationCount() const { return getGame().transform( &KlondikeGame::getFoundationCardCount ); }
        FUNCTION( Watch = "Klondike.Moves", Tooltip = "Moves made in this deal" )
        optional<int32> findMoveCount() const
        {
            return getGame().transform( []( const KlondikeGame& game )
            { return game.getState()._moveCount; } );
        }
        FUNCTION( Watch = "Klondike.Undo", Tooltip = "Moves that can be undone" )
        optional<int32> findUndoCount() const { return getGame().transform( &KlondikeGame::getUndoCount ); }

    private:
        const optional<KlondikeGame>& getGame() const { return kKlondikeField<Game>.read( getTarget() ); }
    };
} // namespace sw

#include "KlondikeGameModeDevEntries.cpp.gen.inl"
