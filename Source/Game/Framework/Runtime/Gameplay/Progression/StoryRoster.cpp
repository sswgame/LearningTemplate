#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/StoryRoster.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    const StoryCharacterDef* StoryRules::findCharacter( const hashed_string& id ) const
    {
        for ( const StoryCharacterDef& def : _listCharacter )
        {
            if ( def._id == id )
                return &def;
        }
        return nullptr;
    }

    bool StoryRoster::switchTo( const StoryRules& rules, const hashed_string& characterID )
    {
        if ( rules.findCharacter( characterID ) == nullptr )
            return false;
        _current = characterID;
        return true;
    }

    optional<hashed_string> StoryRoster::completeChapter( const StoryRules& rules )
    {
        const StoryCharacterDef* pDef = rules.findCharacter( _current );
        if ( pDef == nullptr )
            return nullopt;
        const int32 done = getCompletedCount( _current );
        if ( done >= static_cast<int32>( pDef->_listChapter.size() ) )
            return nullopt;
        ++NamedCount::edit( _listProgress, _current );
        return pDef->_listChapter[static_cast<size_t>( done )];
    }

    bool StoryRoster::isChapterDone( const StoryRules& rules, const hashed_string& chapterID ) const
    {
        for ( const StoryCharacterDef& def : rules._listCharacter )
        {
            const int32 done = getCompletedCount( def._id );
            for ( int32 index = 0; index < done && index < static_cast<int32>( def._listChapter.size() ); ++index )
            {
                if ( def._listChapter[static_cast<size_t>( index )] == chapterID )
                    return true;
            }
        }
        return false;
    }

    optional<hashed_string> StoryRoster::playPartyChat( const StoryRules& rules, const vector<hashed_string>& listParty )
    {
        for ( const PartyChatDef& chat : rules._listChat )
        {
            if ( VectorUtil::contains( _listSeenChat, chat._id ) )
                continue;
            bool bReady = true;
            for ( const hashed_string& member : chat._listMember )
            {
                bReady = bReady && VectorUtil::contains( listParty, member );
            }
            for ( const hashed_string& chapter : chat._listChapter )
            {
                bReady = bReady && isChapterDone( rules, chapter );
            }
            if ( bReady == false )
                continue;
            _listSeenChat.push_back( chat._id );
            return chat._id;
        }
        return nullopt;
    }
} // namespace sw
