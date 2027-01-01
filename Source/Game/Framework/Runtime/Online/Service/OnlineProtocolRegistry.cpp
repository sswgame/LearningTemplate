#include "pch.h"

#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Core/Hash/Hash.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimitSettings.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"

namespace sw
{
    SW_DEFINE_REGISTRY( OnlineProtocolEntry::getEntries, OnlineProtocolEntry::EntryList, RegistrationOrder::ByOrderThenName )

    OnlineProtocolEntry::OnlineProtocolEntry( const utf8* pName, uint16 methodRange, SchemaHashFunction pComputeMethodHash, SchemaHashFunction pComputeMessageHash,
                                              FindMethodIDFunction pFindMethodID, source_location site )
        : _pName{ pName }
        , _pComputeMethodHash{ pComputeMethodHash }
        , _pComputeMessageHash{ pComputeMessageHash }
        , _pFindMethodID{ pFindMethodID }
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

    uint64 OnlineProtocolEntry::computeNameOrderHash( const vector<string>& listMethodName, const vector<string>& listPushName )
    {
        // 이름 사이와 두 목록 사이에 구분자를 두어 ("ab", "c") 와 ("a", "bc"), 메서드 끝과 알림 처음이 섞이지 않게 한다
        StringBuilder<constant::buffer::kMax2048> canonical;
        for ( const string& name : listMethodName )
        {
            canonical.appendFormat( "%#,", name );
        }
        canonical.append( ';' );
        for ( const string& name : listPushName )
        {
            canonical.appendFormat( "%#,", name );
        }
        return LayoutSerializer::computeSchemaHash( LayoutSerializer::kVersion, canonical.view(), {} );
    }

    uint64 OnlineProtocolRegistry::computeSchemaHash()
    {
        Hasher hasher;
        hasher.add( OnlineProtocolConstant::kBaseVersion ).add( LayoutSerializer::getSchemaHash<OnlineLimitSettings>() ); // Hello 답의 몸도 스키마 결합형이다
        for ( const OnlineProtocolEntry* pEntry : OnlineProtocolEntry::getEntries().getItems() )
        {
            hasher.add( pEntry->_methodRange ).add( pEntry->_pComputeMethodHash() ).add( pEntry->_pComputeMessageHash() );
        }
        return hasher.finish();
    }

    optional<uint16> OnlineProtocolRegistry::findMethodID( string_view qualifiedName )
    {
        const size_t separator = qualifiedName.rfind( '.' );
        if ( separator == string_view::npos )
            return nullopt;
        const OnlineProtocolEntry* const pEntry = NamedEntryRegistry<OnlineProtocolEntry>::find( qualifiedName.substr( 0, separator ) );
        if ( pEntry == nullptr )
            return nullopt;
        return pEntry->_pFindMethodID( qualifiedName.substr( separator + 1 ) );
    }
} // namespace sw
