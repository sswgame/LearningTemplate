#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveOpsLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsProtocol.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveEventRules.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Foundation/Network/Request/NetRequestClient.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /// 이벤트 표를 다 읽는 상한이다. 쓰기는 `LiveOpsLimit::kMaxEventCount` 에서 새 이벤트를 거절하고, 다시 읽기 전에 여러 서버가 함께 넘긴 몫과 이미 넘쳐 있던 표는 이 여유로 읽는다(넘으면 읽기가 계속 실패한다)
        constexpr int32 kMaxEventRowRead = LiveOpsLimit::kMaxEventCount * 2;

        const ServiceRecordTable<LiveEventDef>& getEventTable()
        {
            static const ServiceRecordTable<LiveEventDef> s_table{ "liveops_event" };
            return s_table;
        }

        /** @brief 이벤트의 끝 시각을 읽습니다. 반복 이벤트도 끝 시각이 있다(`LiveEventRules::isValid`). */
        [[nodiscard]] bool readEventEndMs( const ServiceRecord& record, UnixMilliseconds& outTime )
        {
            LiveEventDef definition;
            if ( getEventTable().decode( record, definition ) == false )
                return false;
            outTime = definition._end;
            return true;
        }
    } // namespace

    /** @brief 이벤트 테이블을 읽습니다. 손상된 영속 레코드는 건너뛰지 않는다 — 이 읽기를 실패로 두어 이전 값을 지키고 오류 로그를 남긴다. */
    struct LiveOpsStoreJobs
    {
        static ServiceStoreRead<vector<LiveEventDef>> readEvents( IServiceStoreConnection& connection )
        {
            ServiceStoreRead<vector<LiveEventDef>> read;
            // 이벤트 정의는 레이아웃 스키마가 없어 상한을 읽기가 보지 않으므로, 운영 쓰기와 같은 규칙으로 다시 확인한다
            read._result = ServiceRecordReader::readAllValid( connection, getEventTable(), LiveOpsLimit::kMaxEventCount, kMaxEventRowRead, &LiveEventRules::isValid,
                                                              read._value );
            return read;
        }
    };

    LiveOpsLogic::LiveOpsLogic()
        : _listEvent{}
        , _listEventHash{}
        , _listOpenEventSpan{}
        , _listOpenScratch{}
        , _startedBuffer{}
        , _writeQueue{}
        , _dependencies{}
        , _lastOpenHash{ 0 }
        , _reloadJob{}
        , _store{}
        , _bStateChanged{ SW_FALSE }
    {
    }

    LiveOpsLogic::~LiveOpsLogic()
    {
        shutdown();
    }

    void LiveOpsLogic::initialize( const Dependencies& dependencies )
    {
        SW_ASSERT( dependencies._pStore != nullptr );
        SW_ASSERT( dependencies._eventReloadPeriod > Duration::zero() && dependencies._eventStartGrace > Duration::zero() ); // 설정 읽기가 범위(PROPERTY)를 지켰다. 코드로 만든 값이 틀리면 조립 실수다
        _dependencies = dependencies;
        _store.linkStore( dependencies._pStore );
        _reloadJob.setPeriod( dependencies._eventReloadPeriod ); // 첫 틱에 한 번 읽는다
        _lastOpenHash = collectStarts( UnixMilliseconds{ 0 } );  // 빈 상태는 알리지 않는다(이벤트 목록이 비어 시작 쌓기도 없다)
    }

    void LiveOpsLogic::shutdown()
    {
        _store.linkStore( nullptr ); // 남은 일은 조립이 저장소 드레인으로 거둔다(예전과 같이 여기서 기다리지 않는다)
        _dependencies._pBus = nullptr;
    }

    void LiveOpsLogic::update( UnixMilliseconds now )
    {
        if ( _store.hasStore() == false )
            return;
        if ( _reloadJob.tryStart( now ) )
            startReload( now );
        markIfChanged( now ); // 시작, 끝, 회차 경계는 다시 읽지 않아도 열린 이벤트 목록이 바뀐다
    }

    void LiveOpsLogic::startReload( UnixMilliseconds now )
    {
        _store.submit( []( IServiceStoreConnection& connection )
        { return LiveOpsStoreJobs::readEvents( connection ); },
                       [this, now]( ServiceStoreRead<vector<LiveEventDef>>& read )
        { applyReload( std::move( read._value ), read.isOk(), now ); } );
    }

    void LiveOpsLogic::applyReload( vector<LiveEventDef>&& listEvent, bool bReadOk, UnixMilliseconds now )
    {
        _reloadJob.finish();
        if ( bReadOk == false )
            return; // 저장소에 문제가 있으므로 이전 값을 두고 다음 주기에 다시 읽는다
        // 정의 전체(대상 지역 · 출시 비율 · 최소 빌드 · 보임 · 종류 포함)의 해시다. 계정별 목록을 바꾸는 칸이 바뀌면 클라이언트가 다시 받는다
        vector<uint64> listHash;
        listHash.reserve( listEvent.size() );
        for ( const LiveEventDef& definition : listEvent )
        {
            SecretBytes bytes;
            if ( getEventTable().encode( definition, bytes ) == false )
                return; // 코덱이 오류를 남겼다. 읽기 실패와 같이 이전 값을 둔다
            listHash.push_back( Hasher{}.add( bytes.reveal().data(), bytes.reveal().size() ).finish() );
        }
        _listEvent     = std::move( listEvent );
        _listEventHash = std::move( listHash );
        markIfChanged( now );
    }

    bool LiveOpsLogic::takeStateChange()
    {
        const bool bChanged = _bStateChanged == SW_TRUE;
        _bStateChanged      = SW_FALSE;
        return bChanged;
    }

    void LiveOpsLogic::takeStartedEvents( vector<LiveEventStart>& outListStart )
    {
        _startedBuffer.takeAll( outListStart );
    }

    uint64 LiveOpsLogic::collectStarts( UnixMilliseconds now )
    {
        vector<OpenEventSpan>& listOpen = _listOpenScratch;
        listOpen.clear();
        Hasher hasher; // 열린 이벤트의 해시다. 끈 상태는 빈 해시다
        if ( isKillSwitchOff() == false )
        {
            if ( _dependencies._pRemoteConfig != nullptr )
                hasher.add( _dependencies._pRemoteConfig->getSnapshotHash() ); // '@' 값이 바뀌어도 클라이언트가 다시 받게 한다
            for ( size_t index = 0; index < _listEvent.size(); ++index )
            {
                const LiveEventDef& definition = _listEvent[index];
                UnixMilliseconds    windowStart{};
                UnixMilliseconds    windowEnd{};
                if ( LiveEventRules::tryGetOpenSpan( definition, now, windowStart, windowEnd ) == false )
                    continue;
                hasher.add( _listEventHash[index] );
                hasher.add( static_cast<uint64>( windowEnd.count() ) ); // 반복 회차가 바뀌어도 해시가 바뀐다
                const uint64 eventKey = Hash::compute( definition._eventID.data(), definition._eventID.size(), TextCase::Exact );
                listOpen.push_back( OpenEventSpan{ eventKey, windowEnd } );
                const auto isSameSpan = [eventKey, windowEnd]( const OpenEventSpan& window )
                { return window._eventKey == eventKey && window._windowEnd == windowEnd; };
                const bool bKnown      = ContainerUtil::containsIf( _listOpenEventSpan, isSameSpan );
                const bool bJustOpened = now - windowStart <= _dependencies._eventStartGrace;
                if ( bKnown || bJustOpened == false )
                    continue;
                PushNotificationMessage message;
                (void)tryGetParameter( definition._eventID, LiveOpsPushConstant::kTitleParameter, message._titleKey ); // 선택 값이다 — 없으면 비우고 아래가 거른다
                (void)tryGetParameter( definition._eventID, LiveOpsPushConstant::kBodyParameter, message._bodyKey );   // 선택 값이다 — 없으면 비우고 아래가 거른다
                (void)tryGetParameter( definition._eventID, LiveOpsPushConstant::kLinkParameter, message._deepLink );  // 선택 값이다 — 없으면 비우고 아래가 거른다
                if ( message._titleKey.empty() && message._bodyKey.empty() )
                    continue; // 시작 푸시를 달지 않은 이벤트이다
                _startedBuffer.push( LiveEventStart{} );
                LiveEventStart& start = _startedBuffer.getLast();
                start._message        = std::move( message );
                start._listRegion     = definition._listRegion;
                start._eventID        = definition._eventID;
                start._windowEnd      = windowEnd;
            }
        }
        _listOpenEventSpan.swap( listOpen );
        return hasher.finish();
    }

    void LiveOpsLogic::markIfChanged( UnixMilliseconds now )
    {
        const uint64 hash = collectStarts( now );
        if ( hash == _lastOpenHash )
            return;
        _lastOpenHash  = hash;
        _bStateChanged = SW_TRUE;
    }

    bool LiveOpsLogic::isKillSwitchOff() const
    {
        return _dependencies._pRemoteConfig != nullptr && _dependencies._pRemoteConfig->isFeatureEnabled( LiveOpsLogic::kKillSwitchFlag, 0, true ) == false;
    }

    string LiveOpsLogic::resolveValue( const string& value ) const
    {
        const bool bLiteralValue = value.empty() || value.front() != '@' || _dependencies._pRemoteConfig == nullptr;
        if ( bLiteralValue )
            return value;
        // 값은 클라이언트와 푸시로 나간다 — 클라이언트에 보이는 키만 푼다(숨은 서버 설정을 이벤트 정의로 읽어 내지 못한다)
        const string_view key( value.data() + 1, value.size() - 1 );
        optional<string>  resolved = _dependencies._pRemoteConfig->findClientVisibleText( key );
        if ( resolved.has_value() )
            return std::move( *resolved );
        SW_LOG_WARNING_ID( "LiveOpsLogic.LiveOpsRemoteConfigKey", "라이브 운영: 원격 설정 키 '%#' 가 없거나 클라이언트에 보이지 않는다 — 매개변수를 그대로 둔다", value.c_str() );
        return value;
    }

    const LiveEventDef* LiveOpsLogic::findEvent( string_view eventID ) const
    {
        return VectorUtil::findBy<&LiveEventDef::_eventID>( _listEvent, eventID );
    }

    void LiveOpsLogic::computeActiveEvents( AccountID accountID, string_view region, uint32 buildVersion, UnixMilliseconds now, bool bClientOnly,
                                            vector<LiveEventState>& outListEvent ) const
    {
        if ( isKillSwitchOff() )
            return;
        for ( const LiveEventDef& definition : _listEvent )
        {
            UnixMilliseconds windowStart{};
            UnixMilliseconds windowEnd{};
            if ( bClientOnly && definition._bClientVisible == SW_FALSE )
                continue;
            if ( LiveEventRules::tryGetOpenSpan( definition, now, windowStart, windowEnd ) == false ||
                 LiveEventRules::isAudienceMatch( definition, accountID, region, buildVersion ) == false )
                continue;
            if ( static_cast<int32>( outListEvent.size() ) >= LiveOpsLimit::kMaxEventCount )
            {
                SW_LOG_WARNING_ONCE_ID( "LiveOpsLogic.ActiveEventsCut", "[LiveOps] 계정에 열린 이벤트가 %#개를 넘어 앞의 것만 싣습니다", LiveOpsLimit::kMaxEventCount );
                return;
            }
            LiveEventState& state = outListEvent.emplace_back();
            state._eventID        = definition._eventID;
            state._type           = definition._type;
            state._windowEnd      = windowEnd;
            for ( const LiveEventParameter& parameter : definition._listParameter )
            {
                state._listParameter.push_back( LiveEventParameter{ parameter._key, resolveValue( parameter._value ) } );
            }
        }
    }

    bool LiveOpsLogic::isEventActive( string_view eventID, AccountID accountID, string_view region, uint32 buildVersion, UnixMilliseconds now ) const
    {
        const LiveEventDef* pDefinition = findEvent( eventID );
        UnixMilliseconds    windowStart{};
        UnixMilliseconds    windowEnd{};
        return pDefinition != nullptr && isKillSwitchOff() == false && LiveEventRules::tryGetOpenSpan( *pDefinition, now, windowStart, windowEnd ) &&
               LiveEventRules::isAudienceMatch( *pDefinition, accountID, region, buildVersion );
    }

    bool LiveOpsLogic::tryGetParameter( string_view eventID, string_view key, string& outValue ) const
    {
        const LiveEventDef* pDefinition = findEvent( eventID );
        if ( pDefinition == nullptr )
            return false;
        for ( const LiveEventParameter& parameter : pDefinition->_listParameter )
        {
            if ( parameter._key == key )
            {
                outValue = resolveValue( parameter._value );
                return true;
            }
        }
        return false;
    }

    void LiveOpsLogic::setEvent( const LiveEventDef& definition, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag )
    {
        if ( LiveEventRules::isValid( definition ) == false )
        {
            _writeQueue.rejectInvalid( requestTag );
            return;
        }
        // 표가 상한에 닿으면 새 이벤트를 더하지 않는다. 읽기 상한을 넘긴 표는 모든 서버의 다시 읽기를 계속 실패시킨다(고치기 · 지우기는 받는다)
        if ( findEvent( definition._eventID ) == nullptr && static_cast<int32>( _listEvent.size() ) >= LiveOpsLimit::kMaxEventCount )
        {
            _writeQueue.rejectInvalid( requestTag );
            return;
        }
        ServiceAuditedWrite pendingJob;
        pendingJob._change.put( getEventTable(), definition._eventID, definition );
        if ( pendingJob._change.isWellFormed() == false )
        {
            _writeQueue.rejectInvalid( requestTag ); // 표가 오류 로그를 남겼다
            return;
        }
        StringBuilder<constant::buffer::kMax128> subject;
        subject.appendFormat( "liveops/%#", definition._eventID );
        pendingJob.setOperatorAudit( instigator, "liveops.event.put", subject.view(), now, memo );
        submitWrite( std::move( pendingJob ), requestTag );
    }

    void LiveOpsLogic::setEventJSON( string_view definitionJSON, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag )
    {
        LiveEventDef definition;
        if ( LiveOpsProtocol::readEventJSON( definitionJSON, definition ) == false )
        {
            _writeQueue.rejectInvalid( requestTag ); // JSON 이 아니거나 모르는 필드가 있다
            return;
        }
        setEvent( definition, instigator, memo, now, requestTag ); // 규칙 검사는 같은 길(`LiveEventRules::isValid`)이다
    }

    void LiveOpsLogic::collectEventJSON( vector<string>& outListJSON ) const
    {
        outListJSON.clear();
        outListJSON.reserve( _listEvent.size() );
        for ( const LiveEventDef& definition : _listEvent )
        {
            expected<string> text = LiveOpsProtocol::writeEventJSON( definition );
            if ( text.has_value() == false )
            {
                SW_LOG_ERROR_ID( "LiveOpsLogic.EventNotWritable", "Live event '%#' could not be written as JSON: %# - left out of the list", definition._eventID, text.error() );
                continue;
            }
            outListJSON.push_back( std::move( *text ) );
        }
    }

    void LiveOpsLogic::removeEvent( string_view eventID, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag )
    {
        if ( LiveOpsLimit::isValidKey( eventID, LiveOpsLimit::kMaxIDSize ) == false )
        {
            _writeQueue.rejectInvalid( requestTag );
            return;
        }
        ServiceAuditedWrite pendingJob;
        pendingJob._change.erase( getEventTable(), eventID );
        StringBuilder<constant::buffer::kMax128> subject;
        subject.appendFormat( "liveops/%#", eventID );
        pendingJob.setOperatorAudit( instigator, "liveops.event.remove", subject.view(), now, memo );
        submitWrite( std::move( pendingJob ), requestTag );
    }

    ServiceTTLRule LiveOpsLogic::makeEventTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule; // 표가 작아 색인 없이 커서로 훑는다(liveops_push 와 같다)
        rule._table       = getEventTable().getName();
        rule._expireAfter = expireAfter;
        rule._pfnReadTime = &readEventEndMs;
        return rule;
    }

    void LiveOpsLogic::submitWrite( ServiceAuditedWrite&& pendingJob, uint64 requestTag )
    {
        _writeQueue.submit( _store, std::move( pendingJob ), requestTag, [this]
        {
            _reloadJob.request(); // 이 서버는 다음 tick 에 다시 읽고 알린다
            if ( _dependencies._pBus != nullptr )
                (void)LiveOpsLogic::kChangedTopic.publish( *_dependencies._pBus, LiveOpsChanged{} ); // 실패는 발행이 로그로 남겼다. 다른 서버는 주기로 다시 읽는다
        } );
    }
} // namespace sw
