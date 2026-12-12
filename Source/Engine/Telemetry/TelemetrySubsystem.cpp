#include "pch.h"

#include "Engine/Telemetry/TelemetrySubsystem.h"

#include "Core/Algorithm/SampleStatistics.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/PathText.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/PathRules.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/PackEngineSettingsSubsystem.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Config/GameConfig.h"
#include "Engine/Config/PackEngineSettings.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Telemetry/ITelemetryUploader.h"
#include "Engine/Telemetry/TelemetryEvent.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>
#include <cstdio>

namespace sw
{
    namespace
    {
        struct TelemetrySubsystemInternal
        {
            static constexpr uint32 kUnitMask = 0xffffffu;

            /** @brief 해시를 [0, 1] 로 — 표본 비교에 씁니다. */
            static float32 toUnit( uint64 hash ) { return static_cast<float32>( static_cast<uint32>( hash ^ ( hash >> 32 ) ) & kUnitMask ) / static_cast<float32>( kUnitMask ); }

            static bool isSampled( float32 rate, float32 unit ) { return rate >= 1.0f || unit < rate; }

            static void setValueJSON( const JSONValue& target, const TelemetryValue& value )
            {
                switch ( value._type )
                {
                    case TelemetryFieldKind::Bool:
                    {
                        target.setBool( value._bValue == SW_TRUE );
                        break;
                    }
                    case TelemetryFieldKind::Int:
                    {
                        target.setInt( value._integer );
                        break;
                    }
                    case TelemetryFieldKind::Float:
                    {
                        target.setFloat( value._number );
                        break;
                    }
                    case TelemetryFieldKind::String:
                    {
                        target.setString( value._text );
                        break;
                    }
                }
            }

            static void appendValueText( StringBuilder<constant::buffer::kMax512>& text, const TelemetryValue& value )
            {
                switch ( value._type )
                {
                    case TelemetryFieldKind::Bool:
                    {
                        text.append( value._bValue == SW_TRUE ? "true" : "false" );
                        break;
                    }
                    case TelemetryFieldKind::Int:
                    {
                        text.appendFormat( "%#", value._integer );
                        break;
                    }
                    case TelemetryFieldKind::Float:
                    {
                        text.appendFormat( "%.3f", value._number );
                        break;
                    }
                    case TelemetryFieldKind::String:
                    {
                        text.append( value._text.c_str() );
                        break;
                    }
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    TelemetryFrameHistogram::TelemetryFrameHistogram()
        : _listBucket{}
        , _totalMs{ 0.0 }
        , _maxMs{ 0.0f }
        , _count{ 0 }
        , _overflowCount{ 0 }
    {
        _listBucket.assign( kBucketCount, 0u );
    }

    void TelemetryFrameHistogram::add( float32 milliseconds )
    {
        const float32 clamped     = MathUtil::max( 0.0f, milliseconds );
        const uint32  bucketIndex = static_cast<uint32>( clamped / kBucketMs );
        if ( bucketIndex < kBucketCount )
            ++_listBucket[bucketIndex];
        else
            ++_overflowCount;
        _totalMs += static_cast<float64>( clamped );
        _maxMs = MathUtil::max( _maxMs, clamped );
        ++_count;
    }

    void TelemetryFrameHistogram::reset()
    {
        std::fill( _listBucket.begin(), _listBucket.end(), 0u );
        _totalMs       = 0.0;
        _maxMs         = 0.0f;
        _count         = 0;
        _overflowCount = 0;
    }

    float32 TelemetryFrameHistogram::computePercentileMs( uint32 percent ) const
    {
        if ( _count == 0 )
            return 0.0f;
        // 최근접 순위 — 100 프레임의 p99 는 99 번째(위에서 둘째), p50 은 50 번째다.
        const uint64 rank       = SampleStatistics::getNearestRank( _count, percent );
        uint64       cumulative = 0;
        for ( uint32 bucketIndex = 0; bucketIndex < kBucketCount; ++bucketIndex )
        {
            cumulative += _listBucket[bucketIndex];
            if ( cumulative >= rank )
                return ( static_cast<float32>( bucketIndex ) + 0.5f ) * kBucketMs;
        }
        return _maxMs; // 넘침 칸 — 가장 긴 프레임으로 답한다
    }

    TelemetrySubsystem::TelemetrySubsystem()
        : _mutex{}
        , _schema{}
        , _context{}
        , _stats{}
        , _frames{}
        , _consentLink{ kConsentSettingID, &StringUtil::tryParseBool, false, SW_DELEGATE_METHOD( ConsentLink<bool>::Listener, &TelemetrySubsystem::setConsent, this ) }
        , _listPendingLine{}
        , _listBreadcrumb{}
        , _listEventOccurrence{}
        , _spoolFolder{}
        , _currentScene{}
        , _sessionSeconds{ 0.0 }
        , _lastSubmittedJob{ 0 }
        , _flushTimer{}
        , _sequence{ 0 }
        , _breadcrumbHead{ 0 }
        , _bInitialized{ SW_FALSE }
        , _bConsent{ SW_FALSE }
        , _bSessionSampled{ SW_TRUE }
        , _spool{}
    {
    }

    TelemetrySubsystem::~TelemetrySubsystem()
    {
        shutdown(); // 넘긴 일을 모두 기다린다 — 그 뒤 `_spool` 이 스레드를 멈춘다
    }

    void TelemetrySubsystem::initialize( const AbsolutePath& spoolFolder, const TelemetryContext& context )
    {
        using Internal                = TelemetrySubsystemInternal;
        const AbsolutePath folderPath = spoolFolder.join( {} );

        // 스풀 스레드는 쉬고 있다 — 처음이거나, 앞 shutdown 이 넘긴 일을 모두 기다렸다. 지난 실행이 남긴 파일은 스풀이 이어 받는다.
        _spool.begin( folderPath, context );

        ScopedLock<mutex> lock{ _mutex };
        _spoolFolder.set( folderPath );
        _context.set( context );
        _stats = TelemetryStats{};
        _listPendingLine.clear();
        _listBreadcrumb.clear();
        _frames.reset();
        _currentScene.clear();
        _sequence       = 0;
        _breadcrumbHead = 0;
        _sessionSeconds = 0.0;
        _flushTimer.start( _schema.getSettings()._flushSeconds ); // 첫 flush 도 한 간격 뒤다
        _bConsent     = SW_FALSE;
        _bInitialized = SW_TRUE;
        _listEventOccurrence.assign( _schema.getEvents().size(), 0u );
        _bSessionSampled = Internal::isSampled( _schema.getSettings()._sessionSampleRate, Internal::toUnit( Hash::compute( _context->_sessionID, TextCase::IgnoreCase ) ) ) ? SW_TRUE : SW_FALSE;
    }

    void TelemetrySubsystem::shutdown()
    {
        _consentLink.unlink();
        uint64 lastJob = 0;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _mutex };
            if ( _bInitialized == SW_FALSE )
                return;
            if ( _bConsent == SW_TRUE )
            {
                emitSceneSummaryLocked();
                if ( _schema.findEvent( hashed_string( kSessionEndEvent ) ) != nullptr )
                {
                    TelemetryEvent end{ hashed_string( kSessionEndEvent ) };
                    end.setFloat( "seconds", _sessionSeconds );
                    (void)recordLocked( end );
                }
                (void)submitSpoolJobLocked( TelemetrySpoolJobKind::Close );
            }
            _bInitialized = SW_FALSE; // 이 뒤로는 일을 넘기지 않는다
            lastJob       = _lastSubmittedJob;
        }
        // 종료는 마지막 묶음이 디스크 · 끝점에 닿기를 기다린다(기다림은 HTTP 시한까지 — 물러서기 중이면 보내지 않고 다음 실행이 이어 받는다).
        _spool.wait( lastJob, nullptr );
        ScopedLock<mutex> lock{ _mutex };
        if ( _bInitialized == SW_FALSE )
        {
            _spoolFolder.reset(); // initialize 가 한 번 정한다 — 다시 시작할 수 있게 비운다
            _context.reset();
        }
    }

    void TelemetrySubsystem::refreshBuildID()
    {
        _spool.setBuildID( ModuleRegistrationHostSubsystem::findThisBuildIDText() ); // 모듈 표를 걷는 일은 잠금 밖에서
    }

    span<const utf8* const> TelemetrySubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { PackEngineSettingsSubsystem::kSubsystemName, UserSettingsSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SubsystemInitResult TelemetrySubsystem::initializeSubsystem()
    {
        // 문맥은 파일마다 첫 줄 — 크래시 보고 · 로그와 같은 세션 id, 심볼과 짝지을 빌드 id.
        const PackEngineSettings& packSettings = engine::getSubsystem<PackEngineSettings>();
        UserSettingsSubsystem&    userSettings = engine::getSubsystem<UserSettingsSubsystem>();
        const string&             engineSchema = engine::getSubsystem<EngineDefaultAssets>()._telemetrySchema.get();
        TelemetryContext          context;
        context._sessionID   = Process::getSessionID();
        context._buildConfig = build::kConfigName;
        context._platform    = build::kPlatformName;
        context._game        = PathText::getFileNamePart( PathRules::trimTrailingSlashes( engine::getSubsystem<GameConfig>()._packRoot.get() ) );
        refreshBuildID(); // 뒤에 오르는 모듈은 등록 호스트의 알림으로 다시 적는다
        ModuleRegistrationHostSubsystem* const pRegistrationHost = engine::findSubsystem<ModuleRegistrationHostSubsystem>();
        if ( pRegistrationHost != nullptr )
            _moduleImagesSubscription = pRegistrationHost->onModuleImagesChanged().add( SW_DELEGATE_METHOD( Delegate<void()>, &TelemetrySubsystem::refreshBuildID, this ) );
        // 스풀은 사용자 설정 파일 옆이다 — 자동화가 설정 파일 자리를 옮기면(무인 실행 · `-gv_userSettingsFile`) 같이 옮겨 간다.
        const AbsolutePath folder = userSettings.getUserFilePath().getParent().join( "telemetry" );

        // 스키마가 틀려도 기동은 멈추지 않는다 — 스키마에 없는 사건은 기록되지 않을 뿐이다.
        if ( loadSchema( AssetID{ engineSchema } ) == false )
            SW_LOG_ERROR_ID( "Telemetry.EngineTelemetrySchemaNot", "Engine telemetry schema '%#' is not loaded", engineSchema.c_str() );
        if ( packSettings._telemetrySchema.isSet() )
        {
            if ( loadSchema( AssetID{ packSettings._telemetrySchema.get() } ) == false )
                SW_LOG_ERROR_ID( "Telemetry.GameTelemetrySchemaNot", "Game telemetry schema '%#' is not loaded", packSettings._telemetrySchema.c_str() );
        }
        initialize( folder, context );
        // 동의는 플레이어 옵션(기본 꺼짐)이다. 꺼져 있으면 지난 실행이 남긴 스풀까지 지운다.
        linkConsentSetting( userSettings );

        return SubsystemInitResult::Succeeded;
    }

    void TelemetrySubsystem::shutdownSubsystem()
    {
        _moduleImagesSubscription = Subscription{};
        shutdown();
    }

    bool TelemetrySubsystem::loadSchema( const AssetID& assetID )
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
        const bool              bLoaded = _schema.loadFromAsset( assetID );
        _listEventOccurrence.resize( _schema.getEvents().size(), 0u );
        return bLoaded;
    }

    bool TelemetrySubsystem::loadSchemaText( string_view xmlText, string_view sourceName )
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
        const bool              bLoaded = _schema.loadFromDetachedText( xmlText, sourceName );
        _listEventOccurrence.resize( _schema.getEvents().size(), 0u );
        return bLoaded;
    }

    void TelemetrySubsystem::setConsent( bool bEnabled )
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
        const bool              bWasEnabled = _bConsent == SW_TRUE;
        _bConsent                           = bEnabled ? SW_TRUE : SW_FALSE;
        _spool.setUploadConsent( bEnabled ); // 앞서 넘긴 쓰기 일이 지우기보다 먼저 돌며 파일을 올리지 않게, 일을 넘기기 전에 바꾼다
        if ( _bInitialized == SW_FALSE )
            return;
        if ( bEnabled == false )
        {
            _listPendingLine.clear();
            _frames.reset();
            _currentScene.clear();
            (void)submitSpoolJobLocked( TelemetrySpoolJobKind::RemoveAll ); // 앞서 넘긴 쓰기 뒤에 온다 — 그것들이 남긴 파일까지 지운다
            if ( bWasEnabled )
                SW_LOG_INFO_ID( "Telemetry.TelemetryConsentWithdrawnPending", "Telemetry consent withdrawn - pending events and spool files deleted" );
            return;
        }
        if ( bWasEnabled )
            return;
        SW_LOG_INFO_ID( "Telemetry.TelemetryConsentGivenSession", "Telemetry consent given - session %# (%#)", _context->_sessionID.c_str(), _bSessionSampled == SW_TRUE ? "sampled in" : "sampled out" );
        if ( _schema.findEvent( hashed_string( kSessionStartEvent ) ) != nullptr )
            (void)recordLocked( TelemetryEvent{ hashed_string( kSessionStartEvent ) } );
    }

    bool TelemetrySubsystem::hasConsent() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _bConsent == SW_TRUE;
    }

    void TelemetrySubsystem::setUploader( ITelemetryUploader& uploader )
    {
        _spool.setUploader( uploader );
    }

    void TelemetrySubsystem::releaseUploader( ITelemetryUploader& uploader )
    {
        if ( _spool.isUploader( uploader ) == false )
            return;
        uint64 lastJob = 0;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _mutex };
            if ( _bInitialized == SW_TRUE && _bConsent == SW_TRUE )
                (void)submitSpoolJobLocked( TelemetrySpoolJobKind::Close );
            lastJob = _lastSubmittedJob;
        }
        _spool.wait( lastJob, &uploader );
    }

    TelemetryRecordResult TelemetrySubsystem::record( const TelemetryEvent& event )
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
        return recordLocked( event );
    }

    TelemetryRecordResult TelemetrySubsystem::recordLocked( const TelemetryEvent& event )
    {
        if ( _bInitialized == SW_FALSE )
            return TelemetryRecordResult::NotInitialized;
        const TelemetryEventDef* pDef = _schema.findEvent( event.getID() );
        if ( pDef == nullptr )
        {
            ++_stats._rejected;
            SW_LOG_WARNING_ID( "Telemetry.EventNotInSchema", "Telemetry event '%#' is not in the schema - dropped", event.getID().c_str() );
            return TelemetryRecordResult::UnknownEvent;
        }
        // 스키마 대조 — 받는 쪽 테이블과 어긋나는 줄은 쓰지 않는다.
        for ( const TelemetryValue& value : event.getValues() )
        {
            const TelemetryFieldDef* pField   = pDef->findField( value._name );
            const bool               bIntOk   = pField != nullptr && pField->_type == TelemetryFieldKind::Float && value._type == TelemetryFieldKind::Int;
            const bool               bMatches = pField != nullptr && ( pField->_type == value._type || bIntOk );
            if ( bMatches )
                continue;
            ++_stats._rejected;
            SW_LOG_WARNING_ID( "Telemetry.TelemetryEventFieldUnknown", "Telemetry event '%#' field '%#' is unknown or not a %# - dropped", event.getID().c_str(), value._name.c_str(),
                               pField != nullptr ? getEnumName( pField->_type ) : "declared field" );
            return TelemetryRecordResult::InvalidField;
        }
        for ( const TelemetryFieldDef& field : pDef->_listField )
        {
            if ( field._bRequired == SW_FALSE || event.findValue( field._name ) != nullptr )
                continue;
            ++_stats._rejected;
            SW_LOG_WARNING_ID( "Telemetry.RequiredFieldMissing", "Telemetry event '%#' misses required field '%#' - dropped", event.getID().c_str(), field._name.c_str() );
            return TelemetryRecordResult::InvalidField;
        }

        pushBreadcrumbLocked( event );
        if ( _bConsent == SW_FALSE )
        {
            ++_stats._blockedByConsent;
            return TelemetryRecordResult::NoConsent;
        }
        const size_t defIndex   = static_cast<size_t>( pDef - _schema.getEvents().data() );
        const uint32 occurrence = _listEventOccurrence[defIndex]++;
        if ( _bSessionSampled == SW_FALSE || isEventSampledLocked( *pDef, occurrence ) == false )
        {
            ++_stats._sampledOut;
            return TelemetryRecordResult::SampledOut;
        }
        _listPendingLine.push_back( makeEventLineLocked( event, *pDef ) );
        ++_stats._recorded;
        if ( _listPendingLine.size() >= _schema.getSettings()._batchEvents )
            (void)submitSpoolJobLocked( TelemetrySpoolJobKind::Write );
        return TelemetryRecordResult::Recorded;
    }

    bool TelemetrySubsystem::isEventSampledLocked( const TelemetryEventDef& def, uint32 occurrence ) const
    {
        if ( def._sampleRate >= 1.0f )
            return true;
        Hasher hasher;
        hasher.add( _context->_sessionID, TextCase::IgnoreCase ).add( string_view( def._id.c_str(), def._id.size() ), TextCase::IgnoreCase ).add( occurrence );
        const uint64 hash = hasher.finish();
        return TelemetrySubsystemInternal::isSampled( def._sampleRate, TelemetrySubsystemInternal::toUnit( hash ) );
    }

    string TelemetrySubsystem::makeEventLineLocked( const TelemetryEvent& event, const TelemetryEventDef& def ) const
    {
        JSONDocument    doc;
        const JSONValue root = doc.makeObject();
        root.set( "type" ).setString( "event" );
        root.set( "event" ).setString( def._id.c_str() );
        root.set( "seq" ).setUint( _sequence + static_cast<uint64>( _listPendingLine.size() ) );
        root.set( "t" ).setFloat( MathUtil::round( _sessionSeconds * constant::time::kMillisecondsPerSecond ) / constant::time::kMillisecondsPerSecond );
        root.set( "sample" ).setFloat( static_cast<float64>( def._sampleRate ) );
        const JSONValue params = root.set( "fields" );
        params.setObject();
        for ( const TelemetryValue& value : event.getValues() )
        {
            TelemetrySubsystemInternal::setValueJSON( params.set( value._name.c_str() ), value );
        }
        // 텔레메트리 줄은 구조화 로그와 같은 규칙이다(`JSONWriter`) — 잘못된 UTF-8 은 U+FFFD 로 바꾸고 줄을 잃지 않는다.
        return root.describe();
    }

    void TelemetrySubsystem::pushBreadcrumbLocked( const TelemetryEvent& event )
    {
        const uint32 capacity = _schema.getSettings()._breadcrumbCount;
        if ( capacity == 0 )
            return;
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( "%.3f %#", _sessionSeconds, event.getID().c_str() );
        for ( const TelemetryValue& value : event.getValues() )
        {
            text.appendFormat( " %#=", value._name.c_str() );
            TelemetrySubsystemInternal::appendValueText( text, value );
        }
        // 크래시 때 덤프 옆에 쓰이는 고정 고리에도 — 크래시 보고가 묶는다.
        engine::getSubsystem<CrashHandler>().addBreadcrumb( text.view() );
        if ( _listBreadcrumb.size() < capacity )
        {
            _listBreadcrumb.push_back( text.c_str() );
            return;
        }
        _listBreadcrumb[_breadcrumbHead] = text.c_str();
        _breadcrumbHead                  = ( _breadcrumbHead + 1 ) % static_cast<uint32>( _listBreadcrumb.size() );
    }

    void TelemetrySubsystem::collectBreadcrumbs( vector<string>& outListBreadcrumb ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        outListBreadcrumb.clear();
        const size_t count = _listBreadcrumb.size();
        for ( size_t offset = 0; offset < count; ++offset )
        {
            outListBreadcrumb.push_back( _listBreadcrumb[( _breadcrumbHead + offset ) % count] );
        }
    }

    void TelemetrySubsystem::collectSpoolFiles( vector<AbsolutePath>& outListFilePath ) const
    {
        _spool.collectFiles( outListFilePath );
    }

    bool TelemetrySubsystem::isInitialized() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _bInitialized == SW_TRUE;
    }

    bool TelemetrySubsystem::isSessionSampled() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _bSessionSampled == SW_TRUE;
    }

    TelemetryStats TelemetrySubsystem::getStats() const
    {
        TelemetryStats stats;
        {
            ScopedLock<mutex> lock{ _mutex };
            stats = _stats;
        }
        _spool.readStats( stats );
        return stats;
    }

    void TelemetrySubsystem::update( RealSeconds deltaTime )
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
        if ( _bInitialized == SW_FALSE || deltaTime.count() <= 0.0f )
            return;
        _sessionSeconds += static_cast<float64>( deltaTime.count() );
        if ( _bConsent == SW_FALSE )
            return;
        if ( _flushTimer.updateRepeat( deltaTime, _schema.getSettings()._flushSeconds, true ) == false )
            return;
        (void)submitSpoolJobLocked( TelemetrySpoolJobKind::Write ); // 줄이 없어도 넘긴다 — 실패했던 올리기를 물러서기가 끝나면 다시 한다
    }

    void TelemetrySubsystem::recordFrame( string_view sceneID, RealSeconds frameTime )
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
        const bool              bTelemetryDisabled = _bInitialized == SW_FALSE || _bConsent == SW_FALSE || frameTime.count() <= 0.0f;
        if ( bTelemetryDisabled )
            return;
        if ( _currentScene != sceneID )
        {
            emitSceneSummaryLocked();
            _currentScene.assign( sceneID.data(), sceneID.size() );
        }
        _frames.add( frameTime.count() * constant::time::kMillisecondsPerSecond );
    }

    void TelemetrySubsystem::onAfterSceneTick( const EngineFrameContext& context )
    {
        // 장면별 프레임 시간을 모으고 flush 시간이 되면 스풀 워커에 넘긴다(기록 → 시계 순서). 게임 스레드는 디스크 · 망을 기다리지 않는다.
        // 프레임 시간 · flush 시계는 실제 경과다. 게임 시간이면 정지 동안 flush 가 서고 배율이 장면 요약을 바꾼다(언리얼 `stat unit` 도 배율 없는 경과를 잰다).
        recordFrame( context._activeSceneID, context._unscaledDeltaTime );
        update( context._unscaledDeltaTime );
    }

    void TelemetrySubsystem::emitSceneSummaryLocked()
    {
        if ( _frames.getCount() > 0 && _schema.findEvent( hashed_string( kSceneSummaryEvent ) ) != nullptr )
        {
            TelemetryEvent summary{ hashed_string( kSceneSummaryEvent ) };
            summary.setString( "scene", _currentScene.empty() ? string_view( "(none)" ) : string_view( _currentScene ) );
            summary.setInt( "frames", _frames.getCount() );
            summary.setFloat( "seconds", _frames.getTotalMs() / constant::time::kMillisecondsPerSecond );
            summary.setFloat( "avgMs", _frames.getTotalMs() / static_cast<float64>( _frames.getCount() ) );
            summary.setFloat( "p50Ms", static_cast<float64>( _frames.computePercentileMs( SampleStatistics::kPercentMedian ) ) );
            summary.setFloat( "p99Ms", static_cast<float64>( _frames.computePercentileMs( SampleStatistics::kPercentTail ) ) );
            summary.setFloat( "maxMs", static_cast<float64>( _frames.getMaxMs() ) );
            (void)recordLocked( summary );
        }
        _frames.reset();
    }

    void TelemetrySubsystem::flush()
    {
        uint64 lastJob = 0;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _mutex };
            if ( _bInitialized == SW_TRUE && _bConsent == SW_TRUE )
                (void)submitSpoolJobLocked( TelemetrySpoolJobKind::Write );
            lastJob = _lastSubmittedJob;
        }
        _spool.wait( lastJob, nullptr );
    }

    uint64 TelemetrySubsystem::submitSpoolJobLocked( TelemetrySpoolJobKind kind )
    {
        TelemetrySpoolJob job;
        job._kind          = kind;
        job._jobID         = _lastSubmittedJob + 1;
        job._settings      = _schema.getSettings();
        job._schemaVersion = _schema.getVersion();
        job._nowSeconds    = _sessionSeconds;
        job._listLine.swap( _listPendingLine );
        const uint32 lineCount = static_cast<uint32>( job._listLine.size() );
        // 넘기기는 워커 큐의 잠금 한 번이다 — `_mutex` 를 쥔 채 넘겨 일 id 순서와 큐 순서가 같다.
        if ( _spool.submit( job ) == false )
        {
            // 워커는 생성자에서 소멸자까지 돈다 — 받지 않았다면 소멸 중의 호출이다(계약 위반).
            SW_LOG_ERROR_ID( "Telemetry.SpoolWorkerRefusedJob", "Telemetry spool worker is not running - %# events dropped", lineCount );
            return _lastSubmittedJob;
        }
        _sequence += lineCount;
        _lastSubmittedJob += 1;
        return _lastSubmittedJob;
    }
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( TelemetrySubsystem, GameVisible, Process, Startup, (), SW_ENGINE_DEFAULT_FACTORY( TelemetrySubsystem ) );
} // namespace sw
