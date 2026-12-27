#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/StoryRoster.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    const StoryCharacterDef* StoryRules::findCharacter( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&StoryCharacterDef::_id>( _characterList, id );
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
        if ( done >= static_cast<int32>( pDef->_chapters.size() ) )
            return nullopt;
        ++NamedCount::edit( _progressList, _current );
        return pDef->_chapters[static_cast<size_t>( done )];
    }

    bool StoryRoster::isChapterDone( const StoryRules& rules, const hashed_string& chapterID ) const
    {
        for ( const StoryCharacterDef& def : rules._characterList )
        {
            const int32 done = getCompletedCount( def._id );
            for ( int32 index = 0; index < done && index < static_cast<int32>( def._chapters.size() ); ++index )
            {
                if ( def._chapters[static_cast<size_t>( index )] == chapterID )
                    return true;
            }
        }
        return false;
    }

    optional<hashed_string> StoryRoster::playPartyChat( const StoryRules& rules, const vector<hashed_string>& parties )
    {
        for ( const PartyChatDef& chat : rules._chats )
        {
            if ( VectorUtil::contains( _seenChats, chat._id ) )
                continue;
            bool bReady = true;
            for ( const hashed_string& member : chat._members )
            {
                bReady = bReady && VectorUtil::contains( parties, member );
            }
            for ( const hashed_string& chapter : chat._chapters )
            {
                bReady = bReady && isChapterDone( rules, chapter );
            }
            if ( bReady == false )
                continue;
            _seenChats.push_back( chat._id );
            return chat._id;
        }
        return nullopt;
    }
} // namespace sw
