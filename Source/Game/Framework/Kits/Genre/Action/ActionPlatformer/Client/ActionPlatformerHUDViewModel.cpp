#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Client/ActionPlatformerHUDViewModel.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Component/ActionPlatformerGameModeComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    void ActionPlatformerHUDViewModel::show( const ActionPlatformerGameModeComponent& director )
    {
        const ActionRogueRun& rogue  = director.getRogue();
        const string          status = SW_LOCALIZED_MESSAGE( "ActionPlatformer", "Status" )
                                           .addKey( "phase", LocalizedText::makeEnumKey( rogue.getPhase() ) )
                                           .addInteger( "health", rogue.getHealth() )
                                           .addInteger( "mana", rogue.getMana() )
                                           .addInteger( "gold", rogue.getGold() )
                                           .addText( "combo", rogue.getComboID().c_str() )
                                           .addText( "spell", rogue.getSpellID().c_str() )
                                           .str();
        (void)set( _status, string_view{ status } );

        const float3 ratio = director.computeRogueRatio();
        (void)setRatio( _healthRatio, ratio._x );
        (void)setRatio( _manaRatio, ratio._y );
        (void)setRatio( _satietyRatio, ratio._z );
        (void)set( _gold, rogue.getGold() );
        // 음식 · 가면 · 선택지 · 컷신 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다(이름의 원문이 키다).
        string food;
        if ( director.getFoodCount() > 0 )
            food = SW_LOCALIZED_MESSAGE( "ActionPlatformer", "FoodCount" ).addKey( "name", director.findNextFoodName() ).addInteger( "count", director.getFoodCount() ).str();
        (void)set( _food, string_view{ food } );
        (void)set( _maskWorn, director.findMaskName( 0 ) );
        (void)set( _maskSpare, director.findMaskName( 1 ) );
        // 랭크는 가면을 든 칸에만 보인다(빈 칸의 수는 감춘 채 0 이다).
        const optional<int32> wornRank  = director.findMaskRank( 0 );
        const optional<int32> spareRank = director.findMaskRank( 1 );
        (void)set( _maskWornRank, wornRank.has_value() ? *wornRank : 0 );
        (void)set( _maskSpareRank, spareRank.has_value() ? *spareRank : 0 );
        (void)setShown( _maskWornRankVisibility, wornRank.has_value() );
        (void)setShown( _maskSpareRankVisibility, spareRank.has_value() );
        (void)setRatio( _swapReadyRatio, director.computeSwapReadyRatio() );

        const ActionCutsceneDef* pCutscene = director.findCutscene();
        const optional<int32>    panel     = director.findCutscenePanel();
        string_view              cutsceneText;
        if ( pCutscene != nullptr && panel.has_value() )
            cutsceneText = pCutscene->_listPanel[static_cast<size_t>( *panel )]._text;
        (void)set( _cutsceneText, cutsceneText );

        vector<string> listChoice;
        director.describeRogueChoices( listChoice );
        string* const arrField[] = { &_choice1, &_choice2, &_choice3 };
        for ( size_t index = 0; index < SW_COUNT_OF( arrField ); ++index )
        {
            string line;
            if ( index < listChoice.size() )
                line = SW_LOCALIZED_MESSAGE( "ActionPlatformer", "ChoiceSlot" ).addInteger( "slot", static_cast<int64>( index + 1 ) ).addKey( "choice", listChoice[index] ).str();
            (void)set( *arrField[index], string_view{ line } );
        }
    }
} // namespace sw
