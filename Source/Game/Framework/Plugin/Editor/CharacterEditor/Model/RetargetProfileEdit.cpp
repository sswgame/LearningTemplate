#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/RetargetProfileEdit.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

namespace sw::editor
{
    vector<hashed_string> RetargetProfileEdit::parseNames( string_view text )
    {
        vector<hashed_string> listName;
        StringUtil::forEachToken( text, ", ", [&listName]( string_view token )
        {
            if ( token.empty() == false )
                listName.push_back( hashed_string( token ) );
        } );
        return listName;
    }

    string RetargetProfileEdit::joinNames( const vector<hashed_string>& listName )
    {
        string text;
        StringUtil::appendJoined( text, listName, ", ", []( const hashed_string& name )
        { return name.c_str(); } );
        return text;
    }

    bool RetargetProfileEdit::canAddChain( const vector<RetargetChain>& listChain, const hashed_string& name )
    {
        return name.empty() == false && VectorUtil::containsBy<&RetargetChain::_name>( listChain, name ) == false;
    }

    bool RetargetProfileEdit::makeChain( const vector<RetargetChain>& listChain, string_view name, string_view sourceText, string_view targetText, RetargetChain& outChain )
    {
        RetargetChain chain{};
        chain._name           = hashed_string( name );
        chain._listSourceBone = parseNames( sourceText );
        chain._listTargetBone = parseNames( targetText );
        const bool bHasBones  = chain._listSourceBone.empty() == false && chain._listTargetBone.empty() == false;
        if ( canAddChain( listChain, chain._name ) == false || bHasBones == false )
            return false;
        outChain = std::move( chain );
        return true;
    }

    bool RetargetProfileEdit::renameChain( vector<RetargetChain>& inoutListChain, size_t chainIndex, const hashed_string& name )
    {
        if ( chainIndex >= inoutListChain.size() || canAddChain( inoutListChain, name ) == false )
            return false;
        inoutListChain[chainIndex]._name = name;
        return true;
    }

    bool RetargetProfileEdit::canAddPoseBone( const vector<RetargetPoseBone>& listPose, const hashed_string& bone )
    {
        return bone.empty() == false && VectorUtil::containsBy<&RetargetPoseBone::_bone>( listPose, bone ) == false;
    }

    bool RetargetProfileEdit::canAddBonePair( const vector<RetargetBonePair>& listPair, const hashed_string& source, const hashed_string& target )
    {
        return source.empty() == false && target.empty() == false && VectorUtil::containsBy<&RetargetBonePair::_target>( listPair, target ) == false;
    }
} // namespace sw::editor
