#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Client/ActionPlatformerHUDViewModel.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Component/ActionPlatformerGameModeComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    void ActionPlatformerHUDViewModel::show( const ActionPlatformerGameModeComponent& director )
    {
        const ActionRogueRun&                    rogue = director.getRogue();
        StringBuilder<constant::buffer::kMax256> status;
        status.appendFormat( "%#  HP %#  Mana %#  Gold %#  %# %#", getEnumName( rogue.getPhase() ), rogue.getHealth(), rogue.getMana(), rogue.getGold(), rogue.getComboID().c_str(),
                             rogue.getSpellID().c_str() );
        (void)setField( _status, status.view(), "_status" );

        vector<string> listChoice;
        director.describeRogueChoices( listChoice );
        string* const     arrField[]     = { &_choice1, &_choice2, &_choice3 };
        const utf8* const arrFieldName[] = { "_choice1", "_choice2", "_choice3" };
        for ( size_t index = 0; index < SW_COUNT_OF( arrField ); ++index )
        {
            StringBuilder<constant::buffer::kMax128> line;
            if ( index < listChoice.size() )
                line.appendFormat( "%#. %#", index + 1, listChoice[index].c_str() );
            (void)setField( *arrField[index], line.view(), arrFieldName[index] );
        }
    }
} // namespace sw
