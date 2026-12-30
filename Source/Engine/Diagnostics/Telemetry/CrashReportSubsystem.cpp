#include "pch.h"

#include "Engine/Diagnostics/Telemetry/CrashReportSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Diagnostics/CrashContextTable.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/FileUtil.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Gameplay/UserSettings/HardwareDetectionResult.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "sw/config/ScriptReadKeys.gen.h"

namespace sw
{
    namespace
    {
        struct CrashReportSubsystemInternal
        {
            // 열거자 순서의 이름 표 — 항목 수가 열거자 수와 다르면 컴파일이 멈춘다. 리플렉션 `ENUM()` 이름(PascalCase)이 아니라 사용자 설정 선택지 ·
            // 번역 키(`settings.privacy.crashReports.local`)의 소문자 값이다.
            static constexpr auto kArrConsentName = EnumArray<CrashReportConsent, const utf8*>::makeKeyed( {
                {CrashReportConsent::Local, "local"},
                {  CrashReportConsent::Ask,   "ask"},
                { CrashReportConsent::Send,  "send"},
            } );

            static AbsolutePath makeCrashFilePath( const AbsolutePath& folder, string_view sessionID, const utf8* pExtension )
            {
                StringBuilder<constant::buffer::kMax256> name;
                name.appendFormat( "crash_%#.%#", sessionID, pExtension );
                return folder.join( name.c_str() );
            }

            /** @brief 매니페스트의 `files` 배열에 묶은 파일 하나(이름 · 바이트 수)를 더합니다. */
            static void appendFileEntry( const JSONValue& files, const utf8* pName, uint64 byteCount )
            {
                const JSONValue entry = files.appendElement();
                entry.setObject();
                entry.set( CrashReportManifestKey::kName ).setString( pName );
                entry.set( CrashReportManifestKey::kBytes ).setUint( byteCount );
            }

            /** @brief 컨텍스트 파일 이름이면 세션 id 를 꺼냅니다(`crash_<세션>.txt` — `.stack.txt` · `.breadcrumbs.txt` 는 아니다). */
            [[nodiscard]] static bool tryGetSessionOfContextFile( string_view fileName, string& outSessionID )
            {
                const bool bPrefix  = StringUtil::startsWith( fileName, CrashReportStore::kFolderPrefix );
                const bool bContext = StringUtil::endsWith( fileName, ".txt" ) && StringUtil::endsWith( fileName, ".stack.txt" ) == false &&
                                      StringUtil::endsWith( fileName, ".breadcrumbs.txt" ) == false;
                if ( bPrefix == false || bContext == false )
                    return false;
                const size_t prefixLength = StringUtil::strlen( CrashReportStore::kFolderPrefix );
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

            static string readText( const AbsolutePath& path )
            {
                // 묶음 · 로그는 다른 프로세스의 보관 개수 정리(`OutputCleanup`)가 목록을 읽은 뒤에도 지울 수 있다 - 없는 것은 오류가 아니라 빈 내용이다.
                // 상한을 넘는 파일도 빈 내용이다(읽기가 오류로 남긴다).
                string text;
                if ( FileUtil::readOptionalTextFile( path, text, CrashReportManifest::kMaxTextFileBytes ) != ReadResult::Read )
                    text.clear();
                return text;
            }

            /**
             * @brief @p path 의 끝 @p maxBytes 바이트를 @p outText 앞에 붙입니다. 파일 전체 크기를 돌려주고, 없거나 못 읽었으면 0 입니다.
             * @details 잰 크기의 끝만 읽어 할당이 @p maxBytes 를 넘지 않는다. 죽은 세션의 로그라 그 사이 자라지 않는다.
             */
            static uint64 prependTail( const AbsolutePath& path, uint64 maxBytes, string& outText )
            {
                FileStat stat{};
                if ( FileUtil::tryGetFileStat( path, stat ) == false )
                    return 0;
                const uint64  keepBytes = MathUtil::min( stat._sizeBytes, maxBytes );
                vector<uint8> bytes;
                if ( keepBytes != 0 && FileUtil::readFile( path, bytes, ByteRange{ stat._sizeBytes - keepBytes, keepBytes } ).has_value() == false )
                    return 0;
                outText.insert( 0, StringUtil::viewBytes( bytes ) );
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
                        const string name{ PathUtil::getFileNamePart( path.str() ) };
                        const bool   bDumpName = StringUtil::startsWith( name, CrashReportStore::kFolderPrefix ) == false && StringUtil::endsWith( name, suffix );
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

    const utf8* CrashReportSubsystem::toString( CrashReportConsent consent )
    {
        return CrashReportSubsystemInternal::kArrConsentName[consent];
    }

    bool CrashReportSubsystem::parseCrashReportConsent( string_view text, CrashReportConsent& outConsent )
    {
        return EnumRange<CrashReportConsent>::tryGetEnumIf( [text]( CrashReportConsent value )
        { return StringUtil::equals( text, CrashReportSubsystemInternal::kArrConsentName[value] ); }, outConsent );
    }

    CrashReportSubsystem::CrashReportSubsystem()
        : _crashFolder{}
        , _store{}
        , _currentSessionID{}
        , _reporterExecutable{}
        , _consentSettingListener{ kConsentSettingID, &CrashReportSubsystem::parseCrashReportConsent, CrashReportConsent::Local, SW_DELEGATE_METHOD( ConsentSettingListener<CrashReportConsent>::Listener, &CrashReportSubsystem::setConsent, this ) }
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
        _store            = CrashReportStore{ reportsFolder };
        _currentSessionID = string( currentSessionID );
        _bInitialized     = SW_TRUE;
    }

    void CrashReportSubsystem::shutdown()
    {
        _consentSettingListener.unlink();
        _bInitialized = SW_FALSE;
    }

    void CrashReportSubsystem::setConsent( CrashReportConsent consent )
    {
        _consent = consent;
        if ( _bInitialized == SW_TRUE )
            _store.applyConsent( consent ); // 같은 값이어도 다시 맞춘다 — 매니페스트를 못 써 옛 상태로 남은 묶음을 이번에 옮긴다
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
            if ( Internal::tryGetSessionOfContextFile( PathUtil::getFileNamePart( path.str() ), sessionID ) == false || sessionID == _currentSessionID )
                continue;
            if ( createReportFolder( sessionID, path ) )
                ++createdCount;
        }
        if ( createdCount > 0 )
            _store.enforceReportCap();
        return createdCount;
    }

    bool CrashReportSubsystem::createReportFolder( string_view sessionID, const AbsolutePath& contextPath )
    {
        using Internal                  = CrashReportSubsystemInternal;
        const AbsolutePath reportFolder = _store.makeReportFolderPath( sessionID );
        // 묶음은 매니페스트를 쓰고서야 끝난다. 매니페스트 없이 남은 폴더는 원본이 그대로라 다시 묶는다.
        if ( FileUtil::exists( reportFolder.join( CrashReportManifest::kFileName ) ) || FileUtil::ensureFolderExists( reportFolder ).has_value() == false )
            return false;
        if ( FileUtil::isPathUnderFolder( _crashFolder, contextPath ) == false )
        {
            SW_LOG_WARNING_ID( "CrashReport.ContextOutsideCrashFolder", "Crash report: '%#' resolves outside '%#' - not bundled", contextPath.str(), _crashFolder.str() );
            return false;
        }

        CrashReportManifest manifest;
        manifest._session   = string( sessionID );
        manifest._bundledBy = _currentSessionID;
        FileStat contextStat{};
        if ( FileUtil::tryGetFileStat( contextPath, contextStat, FileUtil::StatTarget::FileOrFolder ) )
            manifest._crashTime = contextStat._writeTime / static_cast<uint64>( FileUtil::kFileTimeTicksPerSecond );
        else
            SW_LOG_WARNING_ID( "CrashReport.CrashReportCannotRead", "Crash report: cannot read the time of %# - the bundle carries crashTime 0", contextPath.str() );
        JSONDocument    contextDocument;
        const JSONValue context = contextDocument.makeObject();
        Internal::readContextInto( Internal::readText( contextPath ), context );
        manifest._context._text = context.describe();
        // 자주 보는 칸은 맨 위에 — 받는 쪽 목록 화면이 컨텍스트를 풀지 않고 보인다.
        manifest._reason         = context.get( "reason" ).asString();
        manifest._buildID        = context.get( CrashContextTable::getKeyName( &CrashContextKeys::_pBuildID ) ).asString();
        manifest._build          = context.get( CrashContextTable::getKeyName( &CrashContextKeys::_pBuild ) ).asString();
        manifest._platform       = context.get( CrashContextTable::getKeyName( &CrashContextKeys::_pPlatform ) ).asString();
        manifest._rhi            = context.get( CrashContextTable::getKeyName( &CrashContextKeys::_pRHI ) ).asString();
        manifest._gpu            = context.get( CrashContextTable::getKeyName( &CrashContextKeys::_pGPU ) ).asString();
        const string logFileText = context.get( CrashContextTable::getKeyName( &CrashContextKeys::_pLogFile ) ).asString();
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
        // 시스템 정보는 묶는 지금 읽는다 — 같은 기계의 다음 실행이다.
        const HardwareDetectionResult hardware = HardwareDetectionResult::detect();
        JSONDocument                  systemDocument;
        const JSONValue               system = systemDocument.makeObject();
        system.set( "logicalCores" ).setUint( hardware._logicalCoreCount );
        system.set( "memoryMb" ).setUint( hardware._systemMemoryMb );
        manifest._system._text = system.describe();

        // 크래시 파일은 묶음에 복사하고, 원본은 매니페스트를 쓴 뒤에 지운다(다시 묶지 않게). 먼저 지우면 매니페스트 쓰기가 질 때 크래시가 사라진다.
        // 로그는 복사만 한다. 로그 폴더의 것은 로그 정리가 맡는다.
        JSONDocument            filesDocument;
        const JSONValue         files = filesDocument.makeArray();
        vector<FileWriteTarget> listCopiedSource; // 지울 원본은 가둔 판정 때 연 폴더로 지운다(판정 뒤 링크를 바꿔도 밖을 지우지 않는다)
        for ( const CrashReportStore::CrashFileType& type : CrashReportStore::kArrCrashFile )
        {
            const AbsolutePath source = Internal::makeCrashFilePath( _crashFolder, sessionID, type._pExtension );
            if ( FileUtil::exists( source ) == false )
                continue;
            expected<FileWriteTarget> sourceTarget = FileWriteTarget::open( source );
            if ( sourceTarget.has_value() == false || sourceTarget->isUnder( _crashFolder, RootInclusion::ExcludeRoot ) == false )
            {
                SW_LOG_WARNING_ID( "CrashReport.CrashFileOutsideCrashFolder", "Crash report: '%#' resolves outside '%#' - not bundled", source.str(), _crashFolder.str() );
                continue;
            }
            const AbsolutePath target = reportFolder.join( type._pReportFileName );
            if ( FileUtil::copyFile( source, target ).has_value() == false )
            {
                SW_LOG_WARNING_ID( "CrashReport.CrashReportCouldNot", "Crash report: '%#' could not be copied into the bundle", source.c_str() );
                continue;
            }
            if ( StringUtil::equals( type._pExtension, "breadcrumbs.txt" ) )
                manifest._breadcrumbCount = StringUtil::countChar( Internal::readText( target ), '\n' );
            listCopiedSource.push_back( std::move( *sourceTarget ) );
            uint64   byteCount = 0;
            FileStat targetStat{};
            if ( FileUtil::tryGetFileStat( target, targetStat ) )
                byteCount = targetStat._sizeBytes;
            else
                SW_LOG_WARNING_ID( "CrashReport.CrashReportCannotRead2", "Crash report: cannot read the size of %#", target.str() );
            Internal::appendFileEntry( files, type._pReportFileName, byteCount );
        }
        const string log = bCarryLog ? Internal::collectSessionLog( _crashFolder, sessionID, fixedLogPath, kMaxLogBytes ) : string{};
        if ( log.empty() == false && FileUtil::writeFile( reportFolder.join( CrashReportStore::kLogFileName ), log ).has_value() )
            Internal::appendFileEntry( files, CrashReportStore::kLogFileName, log.size() );
        manifest._files._text = files.describe();
        manifest.setState( CrashReportStore::getInitialState( _consent ) );
        if ( manifest.save( reportFolder ) == false )
        {
            SW_LOG_WARNING_ID( "CrashReport.CrashReportManifestCould", "Crash report: manifest of '%#' could not be written", reportFolder.c_str() );
            return false;
        }
        for ( const FileWriteTarget& source : listCopiedSource )
        {
            (void)FileUtil::removeFile( source ); // 실패는 removeFile 이 경고로 남긴다. 사본과 매니페스트는 이미 묶음에 있다
        }
        SW_LOG_INFO_ID( "CrashReport.CrashReportBundledSession", "Crash report: bundled session %# (%#) into '%#' - %#", sessionID, manifest._reason, reportFolder.c_str(), manifest._state );
        return true;
    }

    bool CrashReportSubsystem::launchReporterProcess() const
    {
        if ( _reporterExecutable.empty() || _store.countPendingUploads() == 0 )
            return false;
        StringBuilder<constant::buffer::kMax512> reporterArgument;
        reporterArgument.appendFormat( "%#=%#", kReporterArgument, _store.getFolder().str() );
        const Process::Command command   = Process::Command::at( _reporterExecutable, { reporterArgument.toString() } );
        const bool             bLaunched = Process::launchDetached( command ).has_value();
        SW_LOG_INFO_ID( "CrashReport.CrashReportReporterProcess", "Crash report: %# the reporter process for '%#'", bLaunched ? "launched" : "could not launch", _store.getFolder().c_str() );
        return bLaunched;
    }

    SubsystemInitResult CrashReportStartupSubsystem::initializeSubsystem()
    {
        // App 이 -crash-reporter 를 알아듣는다(App::initialize 헤드리스 분기). 모은 수는 쓰지 않는다 — 보고 프로세스가 폴더를 다시 본다.
        (void)start( engine::EngineScopeUtil::getSubsystem<CrashReportSubsystem>(), engine::EngineScopeUtil::getSubsystem<UserSettingsSubsystem>(), engine::EngineScopeUtil::getSubsystem<CrashHandler>().getReportFolder(),
                     FileUtil::getExecutablePath() );
        return SubsystemInitResult::Succeeded;
    }

    void CrashReportStartupSubsystem::shutdownSubsystem()
    {
        engine::EngineScopeUtil::getSubsystem<CrashReportSubsystem>().shutdown(); // 동의 구독을 뗀다 — 사용자 설정이 이 뒤에 내려간다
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
        // 묶음은 덤프 · 로그 폴더 옆(`Crashes`)이다. 기본 동의(local)는 묶기만 하고, 보낼 것이 있을 때만 보고 프로세스를 띄운다.
        crashReports.initialize( crashFolder, crashFolder.getParent().join( constant::path::kOutputFolders._pCrashes ), Process::getSessionID() );
        crashReports.linkConsentSetting( settings );
        crashReports.setReporterExecutable( reporterExecutable );
        const uint32 createdCount = crashReports.collectNewCrashes();
        (void)crashReports.launchReporterProcess();
        return createdCount;
    }

    SW_ENGINE_SUBSYSTEM( CrashReportSubsystem, Shared, engine::kDefaultSubsystemFactory );
    SW_ENGINE_SUBSYSTEM( CrashReportStartupSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
