#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGStoryProgress.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    PassiveLoadout& JRPGStoryProgress::editLoadout( const hashed_string& memberID )
    {
        JRPGPassiveMastery* pMastery = VectorUtil::findBy<&JRPGPassiveMastery::_memberID>( _listMastery, memberID );
        if ( pMastery == nullptr )
        {
            _listMastery.push_back( JRPGPassiveMastery{ memberID, PassiveLoadout{} } );
            pMastery = &_listMastery.back();
        }
        return pMastery->_loadout;
    }

    void JRPGStoryProgress::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.reflected( *this );
        io.end();
    }
} // namespace sw
