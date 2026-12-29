#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlinePushRelay.h"

#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    OnlinePushRelayLog::OnlinePushRelayLog( MetricRegistry& registry )
        : _pRejected{ registry.registerCounter( "online_push_relay_rejected_total", "Relayed pushes this process could not convert to its own build (no entry, other body type, unreadable body)" ) }
    {
        // 이름이 고정이라 거절은 같은 이름을 다른 종류로 올린 조립 실수뿐이다 — 세지 않고 서지 않는다.
        if ( _pRejected == nullptr )
            FatalFormat::reportFatalError( "OnlinePushRelayLog could not register online_push_relay_rejected_total (the name is taken by another metric type)" );
    }

    void OnlinePushRelayLog::recordRejected( const OnlinePushRelay& relay, const utf8* pReason ) const
    {
        _pRejected->add(); // 지표는 매번 센다. 로그는 (열거형, 열거자, 이유)마다 한 번이다
        const uint64 key = Hasher{}
                               .add( string_view( relay._pushEnum ), TextCase::IgnoreCase )
                               .add( string_view( relay._pushName ), TextCase::IgnoreCase )
                               .add( string_view( pReason ), TextCase::IgnoreCase )
                               .finish();
        if ( LogOnce::tryClaim( LogOnceType::PushRelayRejected, key ) == false )
            return;
        SW_LOG_ERROR_ID( "OnlinePushRelay.DroppedRelayedPushBody", "Dropped a relayed push %#::%# (body %#): %# - logged once per push and reason", relay._pushEnum.c_str(), relay._pushName.c_str(), relay._bodyType.c_str(), pReason );
    }

    SW_DEFINE_REGISTRATION_LIST( OnlinePushRelayEntry::getEntries, OnlinePushRelayEntry::EntryList, "online push relay", RegistrationOrder::ByOrderThenName )

    OnlinePushRelayEntry::OnlinePushRelayEntry( const utf8* pName, uint16 type, int64 pushValue, FullyQualifiedNameFunction pGetPushEnumFullyQualifiedName, FullyQualifiedNameFunction pGetBodyFullyQualifiedName,
                                                ConvertFunction pConvert, source_location site )
        : _pName{ pName }
        , _pGetPushEnumFullyQualifiedName{ pGetPushEnumFullyQualifiedName }
        , _pGetBodyFullyQualifiedName{ pGetBodyFullyQualifiedName }
        , _pConvert{ pConvert }
        , _pushValue{ pushValue }
        , _type{ type }
        , _autoRegister{ this, &OnlinePushRelayEntry::subscribeOrStop, site }
    {
    }

    Subscription OnlinePushRelayEntry::subscribeOrStop( const OnlinePushRelayEntry* pEntry )
    {
        Subscription subscription = NamedEntryRegistry<OnlinePushRelayEntry>::subscribeEntry( pEntry );
        if ( subscription.isActive() )
            return subscription;
        // 겹친 이름은 목록 정책이 이미 멈췄다. 남은 것은 이름 없는 항목이고 같은 까닭으로 모든 구성에서 멈춘다(정적 초기화 중이라도 `FatalFormat::reportFatalError` 는 표준 오류에 먼저 쓴다).
        // 이미 올라 있는 줄(`AlreadyPresent`)은 오지 않는다. 등록자는 항목의 멤버라 하나뿐이고, 다시 붙일 때는 앞 구독을 먼저 놓는다.
        FatalFormat::reportFatalError( "Online push relay entry could not be registered (missing name)" );
    }

    bool OnlinePushRelayEntry::matches( const OnlinePushRelay& relay ) const
    {
        const hashed_string pushEnum = _pGetPushEnumFullyQualifiedName();
        if ( string_view( pushEnum.c_str() ) != string_view( relay._pushEnum ) )
            return false;
        const utf8* pName = EnumNameCache::findEnumName( pushEnum, _pushValue );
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

    bool OnlinePushRelay::convert( uint16& outType, BitWriter& outBody, const OnlinePushRelayLog& log ) const
    {
        const OnlinePushRelayEntry* pEntry = OnlinePushRelayEntry::find( *this );
        if ( pEntry == nullptr )
        {
            log.recordRejected( *this, "this build has no relay entry for the push" );
            return false;
        }
        if ( string_view( pEntry->_pGetBodyFullyQualifiedName().c_str() ) != string_view( _bodyType ) )
        {
            log.recordRejected( *this, "the push carries another body type in this build" );
            return false;
        }
        if ( pEntry->_pConvert( _bodyBytes, outBody ) == false )
        {
            log.recordRejected( *this, "the body could not be read (semantic version, unknown enumerator, range)" );
            return false;
        }
        outType = pEntry->_type;
        return true;
    }

    void OnlinePushRelay::recordMissingPushName( const hashed_string& pushEnum, int64 value )
    {
        SW_LOG_ERROR_ID( "OnlinePushRelay.PushValueNoReflected", "Push %# value %# has no reflected enumerator name - add ENUM() and a trailing Count enumerator to it; the push is not relayed", pushEnum.c_str(), value );
    }
} // namespace sw
