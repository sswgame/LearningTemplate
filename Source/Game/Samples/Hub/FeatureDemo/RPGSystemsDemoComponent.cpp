#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/RPGSystemsDemoComponent.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        struct RPGSystemsDemoComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "FDRS" };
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
        for ( const RolledOption& option : _listOption )
        {
            if ( option._id == id )
                return option._value;
        }
        return 0;
    }

    void RPGSystemsDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( RPGSystemsDemoComponentInternal::kStateFormat ); // 진행은 상태 칸이라 `reflectedAs` 가 싣는다
    }
} // namespace sw
