#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/RPGSystemsDemoComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        struct RPGSystemsDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDRS" };
        };
    } // namespace

    RPGSystemsDemoComponent::RPGSystemsDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
    {
    }

    RPGSystemsDemoComponent::~RPGSystemsDemoComponent() = default;

    bool RPGSystemsDemoComponent::startGame()
    {
        if ( acquireRequired( _elementChart.path(), _pChart ) == false )
            return false;
        _draw.setSeed( _seed );
        _optionRandom.setSeed( _seed );
        return true;
    }

    bool RPGSystemsDemoComponent::playChat()
    {
        vector<hashed_string> listParty;
        for ( const StoryCharacterDef& character : _storyRules._listCharacter )
        {
            listParty.push_back( character._id );
        }
        return _story.playPartyChat( _storyRules, listParty ).has_value();
    }

    int32 RPGSystemsDemoComponent::getOptionValue( const hashed_string& id ) const
    {
        const RolledOption* const pOption = VectorUtil::findBy<&RolledOption::_id>( _listOption, id );
        return pOption != nullptr ? pOption->_value : 0;
    }

    void RPGSystemsDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( RPGSystemsDemoComponentInternal::kStateFormat ); // 진행은 상태 칸이라 `reflectedAs` 가 싣는다
    }
} // namespace sw
