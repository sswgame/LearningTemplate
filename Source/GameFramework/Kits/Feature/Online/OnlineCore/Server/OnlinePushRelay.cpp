#include "pch.h"

#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/OnlinePushRelay.h"

#include "Core/Hash/StableHash.h"
#include "Core/Log/LogOnce.h"
#include "Core/String/StringUtil.h"

#include "Engine/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct OnlinePushRelayInternal
        {
            /** @brief 거절을 세고, (열거형, 열거자, 이유)마다 한 번 로그를 남깁니다. 세는 것과 "한 번만" 은 `LogOnce` 의 한 호출이다 — 부른 횟수가 곧 거절 수(`getRejectedCount`)다. */
            static void recordRejected( const OnlinePushRelay& relay, const utf8* pReason )
            {
                const uint64 key = ( StableHash::text( relay._pushEnum.data(), relay._pushEnum.size(), TextCase::IgnoreCase ) * 31u ) ^
                                   StableHash::text( relay._pushName.data(), relay._pushName.size(), TextCase::IgnoreCase ) ^ StableHash::text( pReason, StringUtil::strlen( pReason ), TextCase::IgnoreCase );
                if ( LogOnce::tryClaim( LogOnceKind::PushRelayRejected, key ) == false )
                    return;
                SW_LOG_ERROR_ID( "OnlinePushRelay.DroppedRelayedPushBody", "Dropped a relayed push %#::%# (body %#): %# - logged once per push and reason", relay._pushEnum.c_str(), relay._pushName.c_str(), relay._bodyType.c_str(), pReason );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( OnlinePushRelayEntry::getEntries, OnlinePushRelayEntry::EntryList, "online push relay", RegistrationOrder::ByOrderThenName, true )

    OnlinePushRelayEntry::OnlinePushRelayEntry( const utf8* pName, uint16 kind, int64 pushValue, FqnFunction pGetPushEnumFqn, FqnFunction pGetBodyFqn,
                                                ConvertFunction pConvert )
        : _pName{ pName }
        , _pGetPushEnumFqn{ pGetPushEnumFqn }
        , _pGetBodyFqn{ pGetBodyFqn }
        , _pConvert{ pConvert }
        , _pushValue{ pushValue }
        , _kind{ kind }
    {
        if ( NamedEntryRegistry<OnlinePushRelayEntry>::registerEntry( this ) )
            return;
        // 겹친 이름은 목록 정책이 이미 멈췄다. 남은 것은 이름 없는 항목이고 같은 까닭으로 모든 구성에서 멈춘다(정적 초기화 중이라도 `reportFatalError` 는 표준 오류에 먼저 쓴다).
        reportFatalError( "Online push relay entry could not be registered (missing name)" );
    }

    OnlinePushRelayEntry::~OnlinePushRelayEntry()
    {
        NamedEntryRegistry<OnlinePushRelayEntry>::unregisterEntry( this );
    }

    bool OnlinePushRelayEntry::matches( const OnlinePushRelay& relay ) const
    {
        const hashed_string pushEnum = _pGetPushEnumFqn();
        if ( string_view( pushEnum.c_str() ) != string_view( relay._pushEnum ) )
            return false;
        const utf8* pName = findEnumName( pushEnum, _pushValue );
        return pName != nullptr && string_view( pName ) == string_view( relay._pushName );
    }

    const OnlinePushRelayEntry* OnlinePushRelayEntry::find( const OnlinePushRelay& relay )
    {
        for ( const OnlinePushRelayEntry* pEntry : getEntries().getItems() )
        {
            if ( pEntry->matches( relay ) )
                return pEntry;
        }
        return nullptr;
    }

    bool OnlinePushRelay::convert( uint16& outKind, BitWriter& outBody ) const
    {
        const OnlinePushRelayEntry* pEntry = OnlinePushRelayEntry::find( *this );
        if ( pEntry == nullptr )
        {
            OnlinePushRelayInternal::recordRejected( *this, "this build has no relay entry for the push" );
            return false;
        }
        if ( string_view( pEntry->_pGetBodyFqn().c_str() ) != string_view( _bodyType ) )
        {
            OnlinePushRelayInternal::recordRejected( *this, "the push carries another body type in this build" );
            return false;
        }
        if ( pEntry->_pConvert( _bodyBytes, outBody ) == false )
        {
            OnlinePushRelayInternal::recordRejected( *this, "the body could not be read (semantic version, unknown enumerator, range)" );
            return false;
        }
        outKind = pEntry->_kind;
        return true;
    }

    uint64 OnlinePushRelay::getRejectedCount()
    {
        return LogOnce::getAttemptCount( LogOnceKind::PushRelayRejected );
    }

    void OnlinePushRelay::recordMissingPushName( const hashed_string& pushEnum, int64 value )
    {
        SW_LOG_ERROR_ID( "OnlinePushRelay.PushValueNoReflected", "Push %# value %# has no reflected enumerator name - add ENUM() and a trailing Count enumerator to it; the push is not relayed", pushEnum.c_str(), value );
    }
} // namespace sw
