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
        (void)set( _maskWorn, string_view{ makeMaskLine( director.findMaskName( 0 ), director.findMaskRank( 0 ) ) } );
        (void)set( _maskSpare, string_view{ makeMaskLine( director.findMaskName( 1 ), director.findMaskRank( 1 ) ) } );
        (void)setRatio( _swapReadyRatio, director.computeSwapReadyRatio() );

        const ActionCutsceneDef* pCutscene = director.findCutscene();
        const optional<int32>    panel     = director.findCutscenePanel();
        string_view              cutsceneText;
        if ( pCutscene != nullptr && panel.has_value() )
            cutsceneText = pCutscene->_listPanel[static_cast<size_t>( *panel )]._text;
        (void)set( _cutsceneText, cutsceneText );

        vector<string> listChoice;
        director.describeRogueChoices( listChoice );
        string* const arrChoiceText[] = { &_choice1, &_choice2, &_choice3 };
        for ( size_t index = 0; index < SW_COUNT_OF( arrChoiceText ); ++index )
        {
            string line;
            if ( index < listChoice.size() )
                line = SW_LOCALIZED_MESSAGE( "ActionPlatformer", "ChoiceSlot" ).addInteger( "slot", static_cast<int64>( index + 1 ) ).addKey( "choice", listChoice[index] ).str();
            (void)set( *arrChoiceText[index], string_view{ line } );
        }
    }

    string ActionPlatformerHUDViewModel::makeMaskLine( string_view name, optional<int32> rank )
    {
        if ( name.empty() || rank.has_value() == false )
            return string{};
        return SW_LOCALIZED_MESSAGE( "ActionPlatformer", "MaskWithRank" ).addKey( "name", name ).addInteger( "rank", *rank ).str();
    }
} // namespace sw
