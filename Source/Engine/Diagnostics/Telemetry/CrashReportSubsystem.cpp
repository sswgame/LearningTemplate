#include "pch.h"

#include "Engine/Diagnostics/Telemetry/CrashReportSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/pair.h"
#include "Core/Diagnostics/CrashContextTable.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/FileUtil.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/PathRemoval.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Diagnostics/Telemetry/ICrashReportUploader.h"
#include "Engine/Gameplay/UserSettings/HardwareDetectionResult.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "sw/config/ScriptReadKeys.gen.h"

#include <algorithm>
#include <cstdio>

namespace sw
{
    namespace
    {
        struct CrashReportSubsystemInternal
        {
            // 열거자 순서의 이름 표 — 항목 수가 열거자 수와 다르면 컴파일이 멈춘다.
            static constexpr auto kArrConsentName = makeKeyedEnumTable<CrashReportConsent, const utf8*>( {
                {CrashReportConsent::Local, "local"},
                {  CrashReportConsent::Ask,   "ask"},
                { CrashReportConsent::Send,  "send"},
            } );
            static constexpr auto kArrStateName   = makeKeyedEnumTable<CrashReportState, const utf8*>( {
                {           CrashReportState::Local,            "local"},
                {CrashReportState::AwaitingDecision, "awaitingDecision"},
                {          CrashReportState::Queued,           "queued"},
                {            CrashReportState::Sent,             "sent"},
                {        CrashReportState::Declined,         "declined"},
            } );

            /** @brief 크래시 파일(`crash_<세션>.<확장자>`)과 묶음 안 이름입니다. 컨텍스트 파일이 있어야 크래시로 친다. */
            struct CrashFileKind
            {
                const utf8* _pExtension;
                const utf8* _pReportFileName;
            };
            static constexpr CrashFileKind kArrCrashFile[] = {
                {            "txt",             "crash.txt"},
                {            "dmp",             "crash.dmp"},
                {      "stack.txt",       "crash.stack.txt"},
                {"breadcrumbs.txt", "crash.breadcrumbs.txt"},
            };

            /**
             * @brief 이름 표 @p arrName 에서 @p text 의 열거자를 찾습니다. 모르는 이름이면 false 입니다.
             * @details 리플렉션 `ENUM()` 이름(PascalCase)을 쓰지 않는다 — 글은 사용자 설정 선택지 · 번역 키(`settings.privacy.crashReports.local`) · 매니페스트에 저장된 소문자 값이다.
             */
            template <typename E>
            [[nodiscard]] static bool parseName( const EnumArray<E, const utf8*>& arrName, string_view text, E& outValue )
            {
                return tryFindEnumIf( [&]( E value )
                { return StringUtil::equals( text, arrName[value] ); }, outValue );
            }

            static AbsolutePath makeCrashFilePath( const AbsolutePath& folder, string_view sessionID, const utf8* pExtension )
            {
                StringBuilder<constant::buffer::kMax256> name;
                name.appendFormat( "crash_%#.%#", sessionID, pExtension );
                return folder.join( name.c_str() );
            }

            /** @brief 세션 @p sessionID 의 묶음 폴더(`<묶음 폴더>/crash_<세션>`)입니다. */
            static AbsolutePath makeReportFolderPath( const AbsolutePath& reportsFolder, string_view sessionID )
            {
                StringBuilder<constant::buffer::kMax128> reportName;
                reportName.appendFormat( "%#%#", CrashReportSubsystem::kReportFolderPrefix, sessionID );
                return reportsFolder.join( reportName.view() );
            }

            /** @brief 매니페스트의 `files` 배열에 묶은 파일 하나(이름 · 바이트 수)를 더합니다. */
            static void appendFileEntry( const JSONValue& files, const utf8* pName, uint64 byteCount )
            {
                const JSONValue entry = files.pushBack();
                entry.setObject();
                entry.set( CrashReportManifestKey::kName ).setString( pName );
                entry.set( CrashReportManifestKey::kBytes ).setUint( byteCount );
            }

            /** @brief 컨텍스트 파일 이름이면 세션 id 를 꺼냅니다(`crash_<세션>.txt` — `.stack.txt` · `.breadcrumbs.txt` 는 아니다). */
            [[nodiscard]] static bool findSessionOfContextFile( string_view fileName, string& outSessionID )
            {
                const bool bPrefix  = StringUtil::startsWith( fileName, CrashReportSubsystem::kReportFolderPrefix );
                const bool bContext = StringUtil::endsWith( fileName, ".txt" ) && StringUtil::endsWith( fileName, ".stack.txt" ) == false &&
                                      StringUtil::endsWith( fileName, ".breadcrumbs.txt" ) == false;
                if ( bPrefix == false || bContext == false )
                    return false;
                const size_t prefixLength = StringUtil::strlen( CrashReportSubsystem::kReportFolderPrefix );
                outSessionID.assign( fileName.data() + prefixLength, fileName.size() - prefixLength - 4 );
                return outSessionID.empty() == false;
            }

            /** @brief 컨텍스트 파일(`key : value` 줄)을 읽어 @p outRoot 에 넣습니다. */
            static void readContextInto( string_view text, const JSONValue& outContext )
            {
                StringUtil::forEachLine( text, [&]( string_view line )
                {
                    const size_t colon = line.find( ':' );
                    if ( colon == string_view::npos )
                        return;
                    const string_view key   = StringUtil::trim( line.substr( 0, colon ) );
                    const string_view value = StringUtil::trim( line.substr( colon + 1 ) );
                    if ( key.empty() == false )
                        outContext.set( key ).setString( value );
                } );
            }

            struct CrashTimeLess
            {
                bool operator()( const CrashReportSummary& lhs, const CrashReportSummary& rhs ) const { return lhs._crashTime < rhs._crashTime; }
            };

            [[nodiscard]] static bool loadManifest( const AbsolutePath& reportFolder, JSONDocument& outDocument )
            {
                return outDocument.tryParse( readText( reportFolder.join( CrashReportSubsystem::kManifestFileName ) ) );
            }

            [[nodiscard]] static bool saveManifest( const AbsolutePath& reportFolder, const JSONDocument& document )
            {
                return document.saveToFile( reportFolder.join( CrashReportSubsystem::kManifestFileName ), 2 );
            }

            static string readText( const AbsolutePath& path )
            {
                // 묶음 · 로그는 다른 프로세스의 보관 개수 정리(`SavedCleanup`)가 목록을 읽은 뒤에도 지울 수 있다 - 없는 것은 오류가 아니라 빈 내용이다.
                // 상한을 넘는 파일도 빈 내용이다(읽기가 오류로 남긴다). 매니페스트면 그 묶음은 깨진 것으로 건너뛴다.
                string text;
                if ( FileUtil::readOptionalTextFile( path, text, CrashReportSubsystem::kMaxTextFileBytes ) != ReadResult::Read )
                    text.clear();
                return text;
            }

            static CrashReportState getState( const JSONDocument& manifest )
            {
                CrashReportState state = CrashReportState::Local;
                (void)parseName( kArrStateName, manifest.getRoot().get( CrashReportManifestKey::kState ).asString(), state ); // 모르는 이름이면 Local 로 둔다 — 보내지 않는 쪽이 안전하다
                return state;
            }

            static void setState( const JSONDocument& manifest, CrashReportState state ) { manifest.getRoot().set( CrashReportManifestKey::kState ).setString( toString( state ) ); }

            /** @brief 묶음 폴더들(이름 `crash_*`)입니다. */
            static void collectReportFolders( const AbsolutePath& reportsFolder, vector<AbsolutePath>& outListFolder )
            {
                outListFolder.clear();
                vector<AbsolutePath> listFolder;
                if ( FileUtil::isFolder( reportsFolder ) == false || FileUtil::collectFolders( reportsFolder, listFolder, ScanDepth::TopOnly ) == false )
                    return;
                for ( const AbsolutePath& folder : listFolder )
                {
                    if ( StringUtil::startsWith( PathText::getFileNamePart( folder.str() ), CrashReportSubsystem::kReportFolderPrefix ) )
                        outListFolder.push_back( folder );
                }
                VectorUtil::sort( outListFolder );
            }

            /** @brief 묶음이 담는 로그 파일 이름입니다. */
            static constexpr const utf8* kLogFileName = "last.log";

            /** @brief 묶음 폴더가 담을 수 있는 파일 이름(묶기가 쓰는 이름)이면 true 입니다. 매니페스트의 `files[].name` 은 이 이름만 받는다. */
            [[nodiscard]] static bool isReportFileName( string_view name )
            {
                for ( const CrashFileKind& kind : kArrCrashFile )
                {
                    if ( StringUtil::equals( name, kind._pReportFileName ) )
                        return true;
                }
                return StringUtil::equals( name, kLogFileName );
            }

            /**
             * @brief @p path 의 끝 @p maxBytes 바이트를 @p outText 앞에 붙입니다. 파일 전체 크기를 돌려주고, 없거나 못 읽었으면 0 입니다.
             * @details 잰 크기의 끝만 읽어 할당이 @p maxBytes 를 넘지 않는다. 죽은 세션의 로그라 그 사이 자라지 않는다.
             */
            static uint64 prependTail( const AbsolutePath& path, uint64 maxBytes, string& outText )
            {
                FileStat stat{};
                if ( FileUtil::getFileStat( path, stat ) == false )
                    return 0;
                const uint64  keepBytes = std::min( stat._sizeBytes, maxBytes );
                vector<uint8> bytes;
                if ( keepBytes != 0 && FileUtil::readFile( path, bytes, ByteRange{ stat._sizeBytes - keepBytes, keepBytes } ).has_value() == false )
                    return 0;
                outText.insert( 0, reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
                return stat._sizeBytes;
            }

            /**
             * @brief 세션의 로그 — 고정 이름(@p fixedLogPath, 크래시 컨텍스트의 `LogFile`)이면 그 파일, 아니면 크래시 폴더의 `*_<세션>.txt` 를 이름 순으로 이어 끝 @p maxBytes 만 남긴다.
             * @details 폴더 안 링크가 밖 파일을 가리키면 읽지 않는다(읽은 로그는 끝점으로 올라간다). 뒤 파일부터 남은 몫만 끝에서 읽어, 로그가 커도 통째로 메모리에 올리지 않는다.
             */
            static string collectSessionLog( const AbsolutePath& crashFolder, string_view sessionID, const AbsolutePath& fixedLogPath, uint64 maxBytes )
            {
                vector<AbsolutePath> listLog;
                if ( fixedLogPath.empty() == false )
                {
                    listLog.push_back( fixedLogPath );
                }
                else
                {
                    vector<AbsolutePath> listFile;
                    if ( FileUtil::collectFiles( crashFolder, "", listFile, ScanDepth::TopOnly ) == false )
                        return {};
                    VectorUtil::sort( listFile );
                    string suffix( "_" );
                    suffix += sessionID;
                    suffix += ".txt";
                    for ( const AbsolutePath& path : listFile )
                    {
                        const string name{ PathText::getFileNamePart( path.str() ) };
                        const bool   bDumpName = StringUtil::startsWith( name, CrashReportSubsystem::kReportFolderPrefix ) == false && StringUtil::endsWith( name, suffix );
                        if ( bDumpName == false || FileUtil::isPathUnderFolder( crashFolder, path ) == false )
                            continue;
                        listLog.push_back( path );
                    }
                }
                string log;
                uint64 totalBytes = 0;
                for ( size_t index = listLog.size(); index-- > 0; )
                {
                    totalBytes += prependTail( listLog[index], maxBytes - log.size(), log );
                }
                if ( totalBytes > log.size() )
                {
                    StringBuilder<constant::buffer::kMax128> header;
                    header.appendFormat( "[... %# earlier bytes dropped ...]\n", totalBytes - static_cast<uint64>( log.size() ) );
                    log.insert( 0, header.c_str(), header.size() );
                }
                return log;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    const utf8* toString( CrashReportConsent consent )
    {
        return CrashReportSubsystemInternal::kArrConsentName[consent];
    }

    const utf8* toString( CrashReportState state )
    {
        return CrashReportSubsystemInternal::kArrStateName[state];
    }

    bool parseCrashReportConsent( string_view text, CrashReportConsent& outConsent )
    {
        return CrashReportSubsystemInternal::parseName( CrashReportSubsystemInternal::kArrConsentName, text, outConsent );
    }

    CrashReportSubsystem::CrashReportSubsystem()
        : _crashFolder{}
        , _reportsFolder{}
        , _currentSessionID{}
        , _reporterExecutable{}
        , _consentLink{ kConsentSettingID, &parseCrashReportConsent, CrashReportConsent::Local, SW_DELEGATE_METHOD( ConsentLink<CrashReportConsent>::Listener, &CrashReportSubsystem::setConsent, this ) }
        , _consent{ CrashReportConsent::Local }
        , _bInitialized{ SW_FALSE }
    {
    }

    CrashReportSubsystem::~CrashReportSubsystem()
    {
        shutdown();
    }

    void CrashReportSubsystem::initialize( const AbsolutePath& crashFolder, const AbsolutePath& reportsFolder, string_view currentSessionID )
    {
        _crashFolder      = crashFolder.join( {} );
        _reportsFolder    = reportsFolder.join( {} );
        _currentSessionID = string( currentSessionID );
        _bInitialized     = SW_TRUE;
    }

    void CrashReportSubsystem::shutdown()
    {
        _consentLink.unlink();
        _bInitialized = SW_FALSE;
    }

    void CrashReportSubsystem::setConsent( CrashReportConsent consent )
    {
        _consent = consent;
        if ( _bInitialized == SW_TRUE )
            applyConsentToExisting(); // 같은 값이어도 다시 맞춘다 — 매니페스트를 못 써 옛 상태로 남은 묶음을 이번에 옮긴다
    }

    uint32 CrashReportSubsystem::collectNewCrashes()
    {
        using Internal            = CrashReportSubsystemInternal;
        const bool bNoCrashFolder = _bInitialized == SW_FALSE || _crashFolder.empty() || FileUtil::isFolder( _crashFolder ) == false;
        if ( bNoCrashFolder )
            return 0;
        vector<AbsolutePath> listFile;
        if ( FileUtil::collectFiles( _crashFolder, "", listFile, ScanDepth::TopOnly ) == false )
            return 0;
        uint32 createdCount = 0;
        for ( const AbsolutePath& path : listFile )
        {
            string sessionID;
            if ( Internal::findSessionOfContextFile( PathText::getFileNamePart( path.str() ), sessionID ) == false || sessionID == _currentSessionID )
                continue;
            if ( createReportFolder( sessionID, path ) )
                ++createdCount;
        }
        if ( createdCount > 0 )
            enforceReportCap();
        return createdCount;
    }

    bool CrashReportSubsystem::createReportFolder( string_view sessionID, const AbsolutePath& contextPath )
    {
        using Internal                  = CrashReportSubsystemInternal;
        const AbsolutePath reportFolder = Internal::makeReportFolderPath( _reportsFolder, sessionID );
        // 묶음은 매니페스트를 쓰고서야 끝난다. 매니페스트 없이 남은 폴더는 원본이 그대로라 다시 묶는다.
        if ( FileUtil::exists( reportFolder.join( kManifestFileName ) ) || FileUtil::ensureFolderExists( reportFolder ).has_value() == false )
            return false;
        if ( FileUtil::isPathUnderFolder( _crashFolder, contextPath ) == false )
        {
            SW_LOG_WARNING_ID( "CrashReport.ContextOutsideCrashFolder", "Crash report: '%#' resolves outside '%#' - not bundled", contextPath.str(), _crashFolder.str() );
            return false;
        }

        JSONDocument    manifest;
        const JSONValue root = manifest.makeObject();
        root.set( CrashReportManifestKey::kSchema ).setInt( 1 );
        root.set( CrashReportManifestKey::kSession ).setString( sessionID );
        uint64   crashTime = 0; // 초(파일 시계)
        FileStat contextStat{};
        if ( FileUtil::getFileStat( contextPath, contextStat, FileStatTarget::FileOrFolder ) )
            crashTime = contextStat._writeTime / static_cast<uint64>( FileUtil::kFileTimeTicksPerSecond );
        else
            SW_LOG_WARNING_ID( "CrashReport.CrashReportCannotRead", "Crash report: cannot read the time of %# - the bundle carries crashTime 0", contextPath.str() );
        root.set( CrashReportManifestKey::kCrashTime ).setUint( crashTime );
        root.set( "bundledBy" ).setString( _currentSessionID );
        const string    contextText = Internal::readText( contextPath );
        const JSONValue context     = root.set( "context" );
        context.setObject();
        Internal::readContextInto( contextText, context );
        // 자주 보는 칸은 맨 위에 — 받는 쪽 목록 화면이 컨텍스트를 풀지 않고 보인다.
        // 값을 먼저 꺼낸다 — 루트에 칸을 더하면 루트의 멤버 저장소가 옮겨 가 앞서 받은 핸들(context)이 낡는다.
        const string reason      = context.get( "reason" ).asString();
        const string buildID     = context.get( CrashContextTable::getKeyName( CrashContextKey::BuildID ) ).asString();
        const string build       = context.get( CrashContextTable::getKeyName( CrashContextKey::Build ) ).asString();
        const string platform    = context.get( CrashContextTable::getKeyName( CrashContextKey::Platform ) ).asString();
        const string rhi         = context.get( CrashContextTable::getKeyName( CrashContextKey::RHI ) ).asString();
        const string gpu         = context.get( CrashContextTable::getKeyName( CrashContextKey::GPU ) ).asString();
        const string logFileText = context.get( CrashContextTable::getKeyName( CrashContextKey::LogFile ) ).asString();
        // 컨텍스트 파일은 지난 실행이 쓴 글이라 `LogFile` 이 아무 파일이나 가리킬 수 있다. 크래시(로그) 폴더 아래 파일만 읽어 올린다.
        AbsolutePath fixedLogPath;
        bool         bCarryLog = true;
        if ( logFileText.empty() == false )
        {
            const optional<AbsolutePath> logFile = AbsolutePath::tryMake( logFileText );
            bCarryLog                            = logFile.has_value() && FileUtil::isPathUnderFolder( _crashFolder, *logFile );
            if ( bCarryLog )
            {
                fixedLogPath = *logFile;
            }
            else
            {
                SW_LOG_WARNING_ID( "CrashReport.LogFileOutsideCrashFolder", "Crash report: the log file '%#' of session %# is not under '%#' - the bundle carries no log", logFileText,
                                   sessionID, _crashFolder.str() );
            }
        }
        root.set( CrashReportManifestKey::kReason ).setString( reason );
        root.set( "buildID" ).setString( buildID );
        root.set( "build" ).setString( build );
        root.set( "platform" ).setString( platform );
        root.set( "rhi" ).setString( rhi );
        root.set( "gpu" ).setString( gpu );
        // 시스템 정보는 묶는 지금 읽는다 — 같은 기계의 다음 실행이다.
        const HardwareDetectionResult hardware = HardwareDetectionResult::probe();
        const JSONValue               system   = root.set( "system" );
        system.setObject();
        system.set( "logicalCores" ).setUint( hardware._logicalCoreCount );
        system.set( "memoryMb" ).setUint( hardware._systemMemoryMb );

        // 크래시 파일은 묶음에 복사하고, 원본은 매니페스트를 쓴 뒤에 지운다(다시 묶지 않게). 먼저 지우면 매니페스트 쓰기가 질 때 크래시가 사라진다.
        // 로그는 복사만 한다. 로그 폴더의 것은 로그 정리가 맡는다.
        const JSONValue files = root.set( CrashReportManifestKey::kFiles );
        files.setArray();
        uint32                  breadcrumbCount = 0;
        vector<FileWriteTarget> listCopiedSource; // 지울 원본은 가둔 판정 때 연 폴더로 지운다(판정 뒤 링크를 바꿔도 밖을 지우지 않는다)
        for ( const Internal::CrashFileKind& kind : Internal::kArrCrashFile )
        {
            const AbsolutePath source = Internal::makeCrashFilePath( _crashFolder, sessionID, kind._pExtension );
            if ( FileUtil::exists( source ) == false )
                continue;
            expected<FileWriteTarget> sourceTarget = FileWriteTarget::open( source );
            if ( sourceTarget.has_value() == false || sourceTarget->isUnder( _crashFolder, RootInclusion::ExcludeRoot ) == false )
            {
                SW_LOG_WARNING_ID( "CrashReport.CrashFileOutsideCrashFolder", "Crash report: '%#' resolves outside '%#' - not bundled", source.str(), _crashFolder.str() );
                continue;
            }
            const AbsolutePath target = reportFolder.join( kind._pReportFileName );
            if ( FileUtil::copyFile( source, target ).has_value() == false )
            {
                SW_LOG_WARNING_ID( "CrashReport.CrashReportCouldNot", "Crash report: '%#' could not be copied into the bundle", source.c_str() );
                continue;
            }
            if ( StringUtil::equals( kind._pExtension, "breadcrumbs.txt" ) )
                breadcrumbCount = StringUtil::countChar( Internal::readText( target ), '\n' );
            listCopiedSource.push_back( std::move( *sourceTarget ) );
            uint64   byteCount = 0;
            FileStat targetStat{};
            if ( FileUtil::getFileStat( target, targetStat ) )
                byteCount = targetStat._sizeBytes;
            else
                SW_LOG_WARNING_ID( "CrashReport.CrashReportCannotRead2", "Crash report: cannot read the size of %#", target.str() );
            Internal::appendFileEntry( files, kind._pReportFileName, byteCount );
        }
        const string log = bCarryLog ? Internal::collectSessionLog( _crashFolder, sessionID, fixedLogPath, kMaxLogBytes ) : string{};
        if ( log.empty() == false && FileUtil::writeFile( reportFolder.join( Internal::kLogFileName ), log ).has_value() )
            Internal::appendFileEntry( files, Internal::kLogFileName, log.size() );
        root.set( CrashReportManifestKey::kBreadcrumbCount ).setUint( breadcrumbCount );
        root.set( CrashReportManifestKey::kAttempts ).setUint( 0 );
        CrashReportState state = CrashReportState::Local;
        if ( _consent == CrashReportConsent::Ask )
            state = CrashReportState::AwaitingDecision;
        else if ( _consent == CrashReportConsent::Send )
            state = CrashReportState::Queued;
        Internal::setState( manifest, state );
        if ( Internal::saveManifest( reportFolder, manifest ) == false )
        {
            SW_LOG_WARNING_ID( "CrashReport.CrashReportManifestCould", "Crash report: manifest of '%#' could not be written", reportFolder.c_str() );
            return false;
        }
        for ( const FileWriteTarget& source : listCopiedSource )
        {
            (void)FileUtil::removeFile( source ); // 실패는 removeFile 이 경고로 남긴다. 사본과 매니페스트는 이미 묶음에 있다
        }
        SW_LOG_INFO_ID( "CrashReport.CrashReportBundledSession", "Crash report: bundled session %# (%#) into '%#' - %#", sessionID, reason.c_str(), reportFolder.c_str(),
                        toString( state ) );
        return true;
    }

    void CrashReportSubsystem::applyConsentToExisting()
    {
        using Internal = CrashReportSubsystemInternal;
        vector<AbsolutePath> listFolder;
        Internal::collectReportFolders( _reportsFolder, listFolder );
        for ( const AbsolutePath& folder : listFolder )
        {
            JSONDocument manifest;
            if ( Internal::loadManifest( folder, manifest ) == false )
                continue;
            const CrashReportState state     = Internal::getState( manifest );
            CrashReportState       nextState = state;
            const bool             bWaiting  = state == CrashReportState::AwaitingDecision || state == CrashReportState::Queued;
            if ( _consent == CrashReportConsent::Local && bWaiting )
                nextState = CrashReportState::Local; // 철회 — 보내지 않은 것은 기계 안으로
            else if ( _consent == CrashReportConsent::Send && state == CrashReportState::AwaitingDecision )
                nextState = CrashReportState::Queued;
            if ( nextState == state )
                continue;
            Internal::setState( manifest, nextState );
            (void)Internal::saveManifest( folder, manifest ); // 못 쓰면 옛 상태로 남아 다음 동기화가 같은 전환을 다시 한다
        }
    }

    void CrashReportSubsystem::enforceReportCap()
    {
        using Internal = CrashReportSubsystemInternal;
        vector<AbsolutePath> listFolder;
        Internal::collectReportFolders( _reportsFolder, listFolder );
        if ( listFolder.size() <= kMaxReports )
            return;
        // 크래시 시각 순으로 — 오래된 것부터 지운다.
        vector<pair<uint64, AbsolutePath>> listByTime;
        for ( const AbsolutePath& folder : listFolder )
        {
            // 매니페스트를 읽지 못한 묶음은 가장 오래된 것으로 쳐 먼저 지운다(보낼 수 없는 묶음이다).
            JSONDocument manifest;
            uint64       crashTime = 0;
            const bool   bRead     = Internal::loadManifest( folder, manifest ) && manifest.getRoot().readMember( CrashReportManifestKey::kCrashTime, Requirement::Required, crashTime );
            listByTime.push_back( { bRead ? crashTime : 0u, folder } );
        }
        VectorUtil::sort( listByTime );
        vector<AbsolutePath> listClaimed;
        for ( size_t index = 0; index + kMaxReports < listByTime.size(); ++index )
        {
            // 같은 폴더를 쓰는 다른 프로세스(서버 · 클라이언트를 함께 띄운 실행)도 같은 묶음을 정리한다 — 이름을 옮긴 하나만 지운다. 옮기지 못했으면 남이 지우는 중이거나 읽는 중이다(다음 정리가 다시 본다).
            const AbsolutePath&                      report     = listByTime[index].second;
            const string_view                        reportName = PathText::getFileNamePart( report.str() );
            StringBuilder<constant::buffer::kMax256> claimedName;
            claimedName.appendFormat( "removing_%#", reportName );
            const AbsolutePath claimed = report.getParent().join( claimedName.view() );
            if ( FileUtil::renamePath( report, claimed ).has_value() )
                listClaimed.push_back( claimed );
        }
        vector<uint8> listRemoved; // 실패는 removeFolder 가 경고로 남긴다
        (void)engine::removePaths( listClaimed, engine::PathRemoval::Folder, listRemoved );
    }

    void CrashReportSubsystem::collectReports( vector<CrashReportSummary>& outListReport ) const
    {
        using Internal = CrashReportSubsystemInternal;
        outListReport.clear();
        vector<AbsolutePath> listFolder;
        Internal::collectReportFolders( _reportsFolder, listFolder );
        for ( const AbsolutePath& folder : listFolder )
        {
            JSONDocument manifest;
            if ( Internal::loadManifest( folder, manifest ) == false )
                continue;
            const JSONValue root      = manifest.getRoot();
            uint64          crashTime = 0;
            uint32          attempts  = 0;
            if ( root.readMember( CrashReportManifestKey::kCrashTime, Requirement::Required, crashTime ) == false || root.readMember( CrashReportManifestKey::kAttempts, Requirement::Required, attempts ) == false )
                continue; // 깨진 매니페스트 — 읽기가 키와 함께 알렸다
            CrashReportSummary summary;
            summary._sessionID = root.get( CrashReportManifestKey::kSession ).asString();
            summary._folder    = folder.str();
            summary._reason    = root.get( CrashReportManifestKey::kReason ).asString();
            summary._buildID   = root.get( "buildID" ).asString();
            summary._crashTime = crashTime;
            summary._attempts  = attempts;
            summary._state     = Internal::getState( manifest );
            outListReport.push_back( summary );
        }
        VectorUtil::sort<SortStability::Stable>( outListReport, Internal::CrashTimeLess{} );
    }

    bool CrashReportSubsystem::decide( string_view sessionID, bool bSend )
    {
        using Internal                  = CrashReportSubsystemInternal;
        const AbsolutePath reportFolder = Internal::makeReportFolderPath( _reportsFolder, sessionID );
        JSONDocument       manifest;
        if ( Internal::loadManifest( reportFolder, manifest ) == false || Internal::getState( manifest ) != CrashReportState::AwaitingDecision )
            return false;
        Internal::setState( manifest, bSend ? CrashReportState::Queued : CrashReportState::Declined );
        return Internal::saveManifest( reportFolder, manifest );
    }

    uint32 CrashReportSubsystem::countPendingUploads() const
    {
        vector<CrashReportSummary> listReport;
        collectReports( listReport );
        uint32 count = 0;
        for ( const CrashReportSummary& report : listReport )
        {
            count += report._state == CrashReportState::Queued && report._attempts < kMaxAttempts ? 1u : 0u;
        }
        return count;
    }

    bool CrashReportSubsystem::launchReporterProcess() const
    {
        if ( _reporterExecutable.empty() || countPendingUploads() == 0 )
            return false;
        StringBuilder<constant::buffer::kMax512> reporterArgument;
        reporterArgument.appendFormat( "%#=%#", kReporterArgument, _reportsFolder.str() );
        const ProcessCommand command   = ProcessCommand::at( _reporterExecutable, { reporterArgument.toString() } );
        const bool           bLaunched = Process::launchDetached( command ).has_value();
        SW_LOG_INFO_ID( "CrashReport.CrashReportReporterProcess", "Crash report: %# the reporter process for '%#'", bLaunched ? "launched" : "could not launch", _reportsFolder.c_str() );
        return bLaunched;
    }

    uint32 CrashReportSubsystem::runReporter( const AbsolutePath& reportsFolder, IUploader<CrashReportPayload>& uploader )
    {
        using Internal = CrashReportSubsystemInternal;
        vector<AbsolutePath> listFolder;
        Internal::collectReportFolders( reportsFolder.join( {} ), listFolder );
        uint32 sentCount = 0;
        for ( const AbsolutePath& folder : listFolder )
        {
            if ( FileUtil::isPathUnderFolder( reportsFolder, folder ) == false )
            {
                SW_LOG_WARNING_ID( "CrashReport.ReportOutsideReportsFolder", "Crash report: '%#' resolves outside '%#' - not sent", folder.str(), reportsFolder.str() );
                continue;
            }
            JSONDocument manifest;
            if ( Internal::loadManifest( folder, manifest ) == false || Internal::getState( manifest ) != CrashReportState::Queued )
                continue;
            const JSONValue root     = manifest.getRoot();
            uint64          attempts = 0;
            if ( root.readMember( CrashReportManifestKey::kAttempts, Requirement::Required, attempts ) == false || attempts >= kMaxAttempts )
                continue; // 깨진 매니페스트는 보내지 않는다(읽기가 알렸다)
            CrashReportPayload report;
            report._folder                = folder.str();
            report._sessionID             = root.get( CrashReportManifestKey::kSession ).asString();
            expected<string> manifestText = manifest.dump( -1 );
            if ( manifestText.has_value() == false )
            {
                SW_LOG_ERROR_ID( "CrashReportSubsystem.ManifestNotWritable", "Crash report manifest in %# could not be written as JSON: %# - not sent", folder.str(), manifestText.error() );
                continue;
            }
            report._manifest = std::move( *manifestText );
            // 매니페스트는 디스크의 글이다. 묶기가 쓰는 이름만 받고, 링크를 푼 실제 경로도 묶음 폴더 안이어야 읽어 올린다.
            const JSONValue files       = root.get( CrashReportManifestKey::kFiles );
            bool            bFilesValid = true;
            for ( size_t index = 0; index < files.size() && bFilesValid; ++index )
            {
                const string       name = files.at( index ).get( CrashReportManifestKey::kName ).asString();
                const AbsolutePath path = folder.join( name );
                bFilesValid             = Internal::isReportFileName( name ) && FileUtil::isPathUnderFolder( folder, path );
                if ( bFilesValid )
                    report._listFilePath.push_back( path );
                else
                    SW_LOG_ERROR_ID( "CrashReport.ManifestFileRejected", "Crash report manifest in %# lists '%#', which is not a bundle file inside the folder - not sent", folder.str(), name );
            }
            if ( bFilesValid == false )
                continue;
            const TelemetryUploadResult result = uploader.upload( report );
            if ( result == TelemetryUploadResult::Kept )
                continue; // 보내지 않은 업로더(기본)는 시도가 아니다 — 시도 수를 쓰면 끝점을 나중에 정해도 묶음이 상한에 걸려 영영 못 간다. 매니페스트도 쓰지 않아 같은 묶음을 올리는 다른 프로세스와 겹쳐 쓰지 않는다
            // 올리는 동안 게임 프로세스가 동의를 거뒀으면(`applyConsentToExisting` 이 Local 로 썼다) 그 결정을 결과로 덮어쓰지 않는다.
            JSONDocument latest;
            if ( Internal::loadManifest( folder, latest ) == false || Internal::getState( latest ) != CrashReportState::Queued )
            {
                SW_LOG_INFO_ID( "CrashReport.StateChangedDuringUpload", "Crash report in %# left the upload queue while it was being sent - the manifest keeps the new state", folder.str() );
                continue;
            }
            if ( result == TelemetryUploadResult::Sent )
            {
                Internal::setState( latest, CrashReportState::Sent );
                // 받는 쪽이 덤프를 가졌다. 큰 파일만 지우고 매니페스트 · 글 파일은 "무엇을 보냈나" 로 남긴다.
                // 매니페스트를 Sent 로 쓴 뒤에만 지운다 — 못 쓰면 다음 보내기가 덤프째 다시 보낸다(최소 한 번 전송).
                if ( Internal::saveManifest( folder, latest ) )
                {
                    // 올리는 동안 폴더가 링크로 바뀌었을 수 있다. 지우기 바로 앞에서 열어 가두고, 그 핸들로 지운다.
                    const expected<FileWriteTarget> dump = FileWriteTarget::open( folder.join( "crash.dmp" ) );
                    if ( dump.has_value() && dump->isUnder( reportsFolder, RootInclusion::ExcludeRoot ) )
                        (void)FileUtil::removeFile( *dump );
                    else
                        SW_LOG_WARNING_ID( "CrashReport.DumpOutsideReportsFolder", "Crash report: the dump in '%#' resolves outside '%#' - not removed", folder.str(), reportsFolder.str() );
                }
                ++sentCount;
                continue;
            }
            latest.getRoot().set( CrashReportManifestKey::kAttempts ).setUint( attempts + 1 );
            (void)Internal::saveManifest( folder, latest ); // 못 쓰면 옛 시도 수로 남아 다음 보내기가 다시 시도한다
        }
        return sentCount;
    }

} // namespace sw

namespace sw
{
    SubsystemInitResult CrashReportStartupSubsystem::initializeSubsystem()
    {
        // App 이 -crash-reporter 를 알아듣는다(App::initialize 헤드리스 분기). 모은 수는 쓰지 않는다 — 보고 프로세스가 폴더를 다시 본다.
        (void)start( engine::getSubsystem<CrashReportSubsystem>(), engine::getSubsystem<UserSettingsSubsystem>(), engine::getSubsystem<CrashHandler>().getReportFolder(),
                     FileUtil::getExecutablePath() );
        return SubsystemInitResult::Succeeded;
    }

    void CrashReportStartupSubsystem::shutdownSubsystem()
    {
        engine::getSubsystem<CrashReportSubsystem>().shutdown(); // 동의 구독을 뗀다 — 사용자 설정이 이 뒤에 내려간다
    }

    span<const utf8* const> CrashReportStartupSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { UserSettingsSubsystem::kSubsystemName };
        return kArrDependency;
    }

    uint32 CrashReportStartupSubsystem::start( CrashReportSubsystem& crashReports, UserSettingsSubsystem& settings, const AbsolutePath& crashFolder, const AbsolutePath& reporterExecutable )
    {
        if ( crashFolder.empty() )
            return 0;
        // 묶음은 덤프 · 로그 폴더 옆(Saved/CrashReports)이다. 기본 동의(local)는 묶기만 하고, 보낼 것이 있을 때만 보고 프로세스를 띄운다.
        crashReports.initialize( crashFolder, crashFolder.getParent().join( CrashReportSubsystem::kReportsFolderName ), Process::getSessionID() );
        crashReports.linkConsentSetting( settings );
        crashReports.setReporterExecutable( reporterExecutable );
        const uint32 createdCount = crashReports.collectNewCrashes();
        (void)crashReports.launchReporterProcess();
        return createdCount;
    }

    SW_ENGINE_SUBSYSTEM_SLOT( CrashReportSubsystem );
    SW_ENGINE_SUBSYSTEM( CrashReportSubsystem, Shared, engine::kDefaultSubsystemFactory );
    SW_ENGINE_SUBSYSTEM( CrashReportStartupSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
