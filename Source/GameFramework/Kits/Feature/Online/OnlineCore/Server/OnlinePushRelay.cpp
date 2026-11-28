#include "pch.h"

#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/OnlinePushRelay.h"

#include "Core/Hash/HashUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/String/StringUtil.h"

#include "Engine/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct OnlinePushRelayInternal
        {
            /**
             * @brief 등록 목록입니다(함수 정적이라 정적 초기화 순서와 상관없이 처음 쓸 때 선다).
             * @details 겹친 이름은 멈춘다(`Fatal`). 언리얼 · Godot 의 클래스 등록은 오류 뒤 먼저 것을 두지만, 여기서 빠진 항목의 알림은 다른 서버가 조용히 받지 못하고 고칠 곳은 항목 선언이다.
             */
            static SW_DEFINE_REGISTRATION_LIST( getList, FactoryRegistration::FatalList, "online push relay", RegistrationOrder::ByOrderThenName, true )

                /** @brief 거절을 세고, (열거형, 열거자, 이유)마다 한 번 로그를 남깁니다. 세는 것과 "한 번만" 은 `LogOnce` 의 한 호출이다 — 부른 횟수가 곧 거절 수(`getRejectedCount`)다. */
                static void recordRejected( const OnlinePushRelay& relay, const utf8* pReason )
            {
                const uint64 key = ( HashUtil::computeStringHash64( relay._pushEnum.data(), relay._pushEnum.size() ) * 31u ) ^
                                   HashUtil::computeStringHash64( relay._pushName.data(), relay._pushName.size() ) ^ HashUtil::computeStringHash64( pReason, StringUtil::strlen( pReason ) );
                if ( LogOnce::tryClaim( LogOnceKind::PushRelayRejected, key ) == false )
                    return;
                SW_LOG_ERROR_ID( "OnlinePushRelay.DroppedRelayedPushBody", "Dropped a relayed push %#::%# (body %#): %# - logged once per push and reason", relay._pushEnum.c_str(), relay._pushName.c_str(), relay._bodyType.c_str(), pReason );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    OnlinePushRelayEntry::OnlinePushRelayEntry( const utf8* pName, uint16 kind, int64 pushValue, FqnFunction pGetPushEnumFqn, FqnFunction pGetBodyFqn,
                                                ConvertFunction pConvert )
        : FactoryRegistration{}
        , _pGetPushEnumFqn{ pGetPushEnumFqn }
        , _pGetBodyFqn{ pGetBodyFqn }
        , _pConvert{ pConvert }
        , _pushValue{ pushValue }
        , _kind{ kind }
    {
        _pName = pName;
        _order = static_cast<int32>( kind );
        OnlinePushRelayRegistry::registerEntry( this );
    }

    OnlinePushRelayEntry::~OnlinePushRelayEntry()
    {
        OnlinePushRelayRegistry::unregisterEntry( this );
    }

    bool OnlinePushRelayEntry::matches( const OnlinePushRelay& relay ) const
    {
        const hashed_string pushEnum = _pGetPushEnumFqn();
        if ( string_view( pushEnum.c_str() ) != string_view( relay._pushEnum ) )
            return false;
        const utf8* pName = findEnumName( pushEnum, _pushValue );
        return pName != nullptr && string_view( pName ) == string_view( relay._pushName );
    }

    const OnlinePushRelayEntry* OnlinePushRelayRegistry::findEntry( const OnlinePushRelay& relay )
    {
        for ( const FactoryRegistration* pNode : OnlinePushRelayInternal::getList().getItems() )
        {
            const OnlinePushRelayEntry* pEntry = static_cast<const OnlinePushRelayEntry*>( pNode );
            if ( pEntry->matches( relay ) )
                return pEntry;
        }
        return nullptr;
    }

    bool OnlinePushRelayRegistry::convert( const OnlinePushRelay& relay, uint16& outKind, BitWriter& outBody )
    {
        const OnlinePushRelayEntry* pEntry = findEntry( relay );
        if ( pEntry == nullptr )
        {
            OnlinePushRelayInternal::recordRejected( relay, "this build has no relay entry for the push" );
            return false;
        }
        if ( string_view( pEntry->_pGetBodyFqn().c_str() ) != string_view( relay._bodyType ) )
        {
            OnlinePushRelayInternal::recordRejected( relay, "the push carries another body type in this build" );
            return false;
        }
        if ( pEntry->_pConvert( relay._bodyBytes, outBody ) == false )
        {
            OnlinePushRelayInternal::recordRejected( relay, "the body could not be read (semantic version, unknown enumerator, range)" );
            return false;
        }
        outKind = pEntry->_kind;
        return true;
    }

    uint64 OnlinePushRelayRegistry::getRejectedCount()
    {
        return LogOnce::getAttemptCount( LogOnceKind::PushRelayRejected );
    }

    void OnlinePushRelayRegistry::registerEntry( OnlinePushRelayEntry* pEntry )
    {
        if ( FactoryRegistration::addTo( OnlinePushRelayInternal::getList(), pEntry ) )
            return;
        // 겹친 이름은 목록 정책이 이미 멈췄다. 남은 것은 이름 없는 항목이고 같은 까닭으로 모든 구성에서 멈춘다(정적 초기화 중이라도 `reportFatalError` 는 표준 오류에 먼저 쓴다).
        reportFatalError( "Online push relay entry could not be registered (missing name)" );
    }

    void OnlinePushRelayRegistry::unregisterEntry( OnlinePushRelayEntry* pEntry )
    {
        (void)OnlinePushRelayInternal::getList().remove( pEntry ); // 올라 있지 않은 것을 빼는 것은 할 일이 없다
    }

    void OnlinePushRelayRegistry::recordMissingPushName( const hashed_string& pushEnum, int64 value )
    {
        SW_LOG_ERROR_ID( "OnlinePushRelay.PushValueNoReflected", "Push %# value %# has no reflected enumerator name - add ENUM() and a trailing Count enumerator to it; the push is not relayed", pushEnum.c_str(), value );
    }
} // namespace sw
