#include "pch.h"

#include "GameFramework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Core/Hash/HashUtil.h"

#include "Engine/Reflection/EnumNameCache.h"
#include "Engine/Reflection/TypeRegistry.h"

#include "GameFramework/Runtime/Online/Service/OnlineMethodTable.h"

namespace sw
{
    namespace
    {
        struct OnlineProtocolRegistryInternal
        {
            /** @brief 등록 목록입니다(함수 정적이라 정적 초기화 순서와 상관없이 처음 쓸 때 선다). 겹친 이름은 멈춘다: 빠진 항목은 스키마 해시에서 빠져 이 빌드가 다른 서버와 어긋난다. */
            static SW_DEFINE_REGISTRATION_LIST( getList, FactoryRegistration::FatalList, "Online protocol", RegistrationOrder::ByOrderThenName, true )
        };
    } // namespace
} // namespace sw

namespace sw
{
    OnlineProtocolEntry::OnlineProtocolEntry( const utf8* pName, uint16 methodRange, SchemaHashFunction pComputeMethodHash, SchemaHashFunction pComputeMessageHash )
        : FactoryRegistration{}
        , _pComputeMethodHash{ pComputeMethodHash }
        , _pComputeMessageHash{ pComputeMessageHash }
        , _methodRange{ methodRange }
    {
        _pName = pName;
        _order = static_cast<int32>( methodRange );
        OnlineProtocolRegistry::registerEntry( this );
    }

    OnlineProtocolEntry::~OnlineProtocolEntry()
    {
        OnlineProtocolRegistry::unregisterEntry( this );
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

    vector<string> OnlineProtocolEntry::collectEnumNames( const hashed_string& enumFqn, const int32 count )
    {
        vector<string> listName;
        if ( count == 0 )
            return listName; // 이름이 없는 빈 표(`OnlineNoPushName`)는 리플렉션을 찾지 않는다
        // 해시는 핸드셰이크 때(타입 등록이 끝난 뒤) 계산하므로 레지스트리와 로거가 있다
        for ( int32 index = 0; index < count; ++index )
        {
            const utf8* pName = findEnumName( enumFqn, index );
            if ( pName == nullptr )
                reportFatalError( "Online method table '%#' has no reflected name for value %# - add ENUM() and a trailing Count enumerator to it", enumFqn.c_str(), index );
            listName.push_back( pName );
        }
        return listName;
    }

    void OnlineProtocolRegistry::registerEntry( OnlineProtocolEntry* pEntry )
    {
        if ( FactoryRegistration::addTo( OnlineProtocolRegistryInternal::getList(), pEntry ) )
            return;
        // 겹친 이름은 목록 정책이 이미 멈췄다. 남은 것은 이름 없는 항목이고 같은 까닭(해시가 키트 목록과 어긋난다)으로 모든 구성에서 멈춘다.
        // 정적 초기화 중이라 로거가 아직 없을 수 있어 `reportFatalError` 는 표준 오류에 먼저 쓴다.
        reportFatalError( "Online protocol entry could not be registered (missing name)" );
    }

    void OnlineProtocolRegistry::unregisterEntry( OnlineProtocolEntry* pEntry )
    {
        (void)OnlineProtocolRegistryInternal::getList().remove( pEntry ); // 올라 있지 않은 것을 빼는 것은 할 일이 없다
    }

    uint64 OnlineProtocolRegistry::computeSchemaHash()
    {
        uint64 hash = HashUtil::combine( 0, OnlineProtocolConstant::kBaseVersion );
        for ( const FactoryRegistration* pNode : OnlineProtocolRegistryInternal::getList().getItems() )
        {
            const OnlineProtocolEntry* pEntry = static_cast<const OnlineProtocolEntry*>( pNode );
            hash                              = HashUtil::combine( hash, pEntry->_methodRange );
            hash                              = HashUtil::combine( hash, pEntry->_pComputeMethodHash() );
            hash                              = HashUtil::combine( hash, pEntry->_pComputeMessageHash() );
        }
        return hash;
    }
} // namespace sw
