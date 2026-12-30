#include "pch.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Core/Hash/Hash.h"
#include "Core/String/StringUtil.h"

#include "Engine/World/Object/Component/StateHashContext.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    string GameObjectHandle::toText() const
    {
        return to_string( _value );
    }

    bool GameObjectHandle::assign( const string_view text )
    {
        uint64     value{ 0 }; // 뒤에 다른 글이 붙으면 앞 숫자를 쓴 채 실패한다 — 멤버에 바로 읽지 않는다
        const bool bParsed = StringUtil::parseUint64( StringUtil::trim( text ), value, StringUtil::kDecimalBase );
        if ( bParsed )
            _value = value;
        return bParsed;
    }

    string GameObjectHandle::toString() const
    {
        return to_string( objectID() );
    }

    void GameObjectHandle::hashState( Hasher& inoutHasher, const StateHashContextBase& context ) const
    {
        if ( objectID() == 0 )
        {
            inoutHasher.add( uint8{ 0 } );
            return;
        }
        const GameObjectManager* const pManager = static_cast<const StateHashContext&>( context )._pManager;
        const GameObject* const        pTarget  = pManager != nullptr ? pManager->resolveGameObject( *this ) : nullptr;
        if ( pTarget == nullptr )
        {
            inoutHasher.add( uint8{ 2 } );
            return;
        }
        inoutHasher.add( uint8{ 1 } );
        inoutHasher.add( pTarget->getName() );
    }
} // namespace sw
