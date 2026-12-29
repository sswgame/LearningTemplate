#include "pch.h"

#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Core/Hash/Hash.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( OnlineProtocolEntry::getEntries, OnlineProtocolEntry::EntryList, "Online protocol", RegistrationOrder::ByOrderThenName )

    OnlineProtocolEntry::OnlineProtocolEntry( const utf8* pName, uint16 methodRange, SchemaHashFunction pComputeMethodHash, SchemaHashFunction pComputeMessageHash,
                                              source_location site )
        : _pName{ pName }
        , _pComputeMethodHash{ pComputeMethodHash }
        , _pComputeMessageHash{ pComputeMessageHash }
        , _methodRange{ methodRange }
        , _autoRegister{ this, &OnlineProtocolEntry::subscribeOrStop, site }
    {
    }

    Subscription OnlineProtocolEntry::subscribeOrStop( const OnlineProtocolEntry* pEntry )
    {
        Subscription subscription = NamedEntryRegistry<OnlineProtocolEntry>::subscribeEntry( pEntry );
        if ( subscription.isActive() )
            return subscription;
        // 겹친 이름은 목록 정책이 이미 멈췄다. 남은 것은 이름 없는 항목이고 같은 까닭(해시가 키트 목록과 어긋난다)으로 모든 구성에서 멈춘다.
        // 이미 올라 있는 줄(`AlreadyPresent`)은 오지 않는다. 등록자는 항목의 멤버라 하나뿐이고, 다시 붙일 때는 앞 구독을 먼저 놓는다.
        // 정적 초기화 중이면 로거가 아직 없을 수 있어 `FatalFormat::reportFatalError` 는 표준 오류에 먼저 쓴다.
        FatalFormat::reportFatalError( "Online protocol entry could not be registered (missing name)" );
    }

    uint64 OnlineProtocolEntry::computeNameOrderHash( const vector<string>& methodNames, const vector<string>& pushNames )
    {
        // 이름 사이와 두 목록 사이에 구분자를 두어 ("ab", "c") 와 ("a", "bc"), 메서드 끝과 알림 처음이 섞이지 않게 한다
        StringBuilder<constant::buffer::kMax2048> canonical;
        for ( const string& name : methodNames )
        {
            canonical.appendFormat( "%#,", name );
        }
        canonical.append( ';' );
        for ( const string& name : pushNames )
        {
            canonical.appendFormat( "%#,", name );
        }
        return LayoutSerializer::computeSchemaHash( LayoutSerializer::kVersion, canonical.view(), {} );
    }

    vector<string> OnlineProtocolEntry::collectEnumNames( const hashed_string& enumFullyQualifiedName, const int32 count )
    {
        vector<string> names;
        if ( count == 0 )
            return names; // 이름이 없는 빈 표(`OnlineNoPushID`)는 리플렉션을 찾지 않는다
        // 해시는 핸드셰이크 때(타입 등록이 끝난 뒤) 계산하므로 레지스트리와 로거가 있다
        for ( int32 index = 0; index < count; ++index )
        {
            const utf8* pName = EnumNameCache::findEnumName( enumFullyQualifiedName, index );
            if ( pName == nullptr )
                FatalFormat::reportFatalError( "Online method table '%#' has no reflected name for value %# - add ENUM() and a trailing Count enumerator to it", enumFullyQualifiedName.c_str(), index );
            names.push_back( pName );
        }
        return names;
    }

    uint64 OnlineProtocolRegistry::computeSchemaHash()
    {
        Hasher hasher;
        hasher.add( OnlineProtocolConstant::kBaseVersion );
        for ( const OnlineProtocolEntry* pEntry : OnlineProtocolEntry::getEntries().getItems() )
        {
            hasher.add( pEntry->_methodRange ).add( pEntry->_pComputeMethodHash() ).add( pEntry->_pComputeMessageHash() );
        }
        return hasher.finish();
    }
} // namespace sw
