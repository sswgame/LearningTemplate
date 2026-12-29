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

#include "Engine/Base/PathRemovalType.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Diagnostics/Telemetry/ICrashReportUploader.h"
#include "Engine/Gameplay/UserSettings/HardwareDetectionResult.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "sw/config/ScriptReadKeys.gen.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ScopedStartupTypeRegistry.h"

#include <cstdio>

namespace sw
{
    namespace
    {
        struct CrashReportSubsystemInternal
        {
            // 열거자 순서의 이름 표 — 항목 수가 열거자 수와 다르면 컴파일이 멈춘다.
            static constexpr auto kArrConsentName = EnumArray<CrashReportConsent, const utf8*>::makeKeyed( {
                {CrashReportConsent::Local, "local"},
                {  CrashReportConsent::Ask,   "ask"},
                { CrashReportConsent::Send,  "send"},
            } );
            static constexpr auto kArrStateName   = EnumArray<CrashReportState, const utf8*>::makeKeyed( {
                {           CrashReportState::Local,            "local"},
                {CrashReportState::AwaitingDecision, "awaitingDecision"},
                {          CrashReportState::Queued,           "queued"},
                {            CrashReportState::Sent,             "sent"},
                {        CrashReportState::Declined,         "declined"},
            } );

            /** @brief 크래시 파일(`crash_<세션>.<확장자>`)과 묶음 안 이름입니다. 컨텍스트 파일이 있어야 크래시로 친다. */
            struct CrashFileType
            {
                const utf8* _pExtension;
                const utf8* _pReportFileName;
            };
            static constexpr CrashFileType kArrCrashFile[] = {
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
                return EnumTableUtil::tryGetEnumIf( [&]( E value )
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
                const JSONValue entry = files.appendElement();
                entry.setObject();
                entry.set( CrashReportManifestKey::kName ).setString( pName );
                entry.set( CrashReportManifestKey::kBytes ).setUint( byteCount );
            }

            /** @brief 컨텍스트 파일 이름이면 세션 id 를 꺼냅니다(`crash_<세션>.txt` — `.stack.txt` · `.breadcrumbs.txt` 는 아니다). */
            [[nodiscard]] static bool tryGetSessionOfContextFile( string_view fileName, string& outSessionID )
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

            /**
             * @brief 묶음의 매니페스트를 읽습니다. 없으면(다른 프로세스가 지운 묶음) 조용히, 깨졌으면 칸 읽기가 오류로 알리고 비어 있습니다.
             * @details 묶음은 다른 판의 실행이 남겼을 수 있다. 모르는 키 하나로 크래시 보고를 잃지 않게 바깥 문서로 읽는다. 상태를 바꿔 다시 쓰면 그 키는 빠진다.
             */
            [[nodiscard]] static optional<CrashReportManifest> loadManifest( const AbsolutePath& reportFolder )
            {
                const AbsolutePath path = reportFolder.join( CrashReportSubsystem::kManifestFileName );
                const string       text = readText( path );
                if ( text.empty() )
                    return nullopt;
                const ScopedStartupTypeRegistry startupTypeRegistry{ ReflectTypeName::typeFullyQualifiedName<CrashReportManifest>() }; // 보고 프로세스는 엔진 없이 돈다
                vector<string>                  listIgnoredKey;
                auto [manifest, bRead] = JSONFields::readExternalText<CrashReportManifest>( text, path.str(), listIgnoredKey );
                return bRead ? optional<CrashReportManifest>{ std::move( manifest ) } : nullopt;
            }

            [[nodiscard]] static bool saveManifest( const AbsolutePath& reportFolder, const CrashReportManifest& manifest )
            {
                const ScopedStartupTypeRegistry startupTypeRegistry{ ReflectTypeName::typeFullyQualifiedName<CrashReportManifest>() };
                return JSONSerializer::saveToFile( reportFolder.join( CrashReportSubsystem::kManifestFileName ), &manifest, *CrashReportManifest::StaticType(), SerializeWriteParams().withIndent( 2 ) );
            }

            /** @brief 올릴 매니페스트의 한 줄 글입니다. */
            [[nodiscard]] static expected<string> makeManifestText( const CrashReportManifest& manifest )
            {
                const ScopedStartupTypeRegistry startupTypeRegistry{ ReflectTypeName::typeFullyQualifiedName<CrashReportManifest>() };
                return JSONSerializer::serialize( &manifest, *CrashReportManifest::StaticType() );
            }

            /** @brief 매니페스트가 적은 파일들입니다. `files` 를 적지 않았으면 빈 목록, 읽지 못하면 비어 있습니다(읽기가 알린다). 모르는 키는 `loadManifest` 처럼 넘긴다. */
            [[nodiscard]] static optional<vector<CrashReportFileEntry>> readFileEntries( const CrashReportManifest& manifest, string_view sourceName )
            {
                vector<CrashReportFileEntry>    listFile;
                vector<string>                  listIgnoredKey;
                const ScopedStartupTypeRegistry startupTypeRegistry{ ReflectTypeName::typeFullyQualifiedName<CrashReportFileEntry>() };
                if ( manifest._files._text.empty() == false && JSONFields::readExternalListText( manifest._files._text, sourceName, listFile, listIgnoredKey ) == false )
                    return nullopt;
                return listFile;
            }

            static string readText( const AbsolutePath& path )
            {
                // 묶음 · 로그는 다른 프로세스의 보관 개수 정리(`OutputCleanup`)가 목록을 읽은 뒤에도 지울 수 있다 - 없는 것은 오류가 아니라 빈 내용이다.
                // 상한을 넘는 파일도 빈 내용이다(읽기가 오류로 남긴다). 매니페스트면 그 묶음은 깨진 것으로 건너뛴다.
                string text;
                if ( FileUtil::readOptionalTextFile( path, text, CrashReportSubsystem::kMaxTextFileBytes ) != ReadResult::Read )
                    text.clear();
                return text;
            }

            static CrashReportState getState( const CrashReportManifest& manifest )
            {
                CrashReportState state = CrashReportState::Local;
                (void)parseName( kArrStateName, manifest._state, state ); // 모르는 이름이면 Local 로 둔다 — 보내지 않는 쪽이 안전하다
                return state;
            }

            /** @brief 묶음 폴더들(이름 `crash_*`)입니다. */
            static void collectReportFolders( const AbsolutePath& reportsFolder, vector<AbsolutePath>& outListFolder )
            {
                outListFolder.clear();
                vector<AbsolutePath> listFolder;
                if ( FileUtil::isFolder( reportsFolder ) == false || FileUtil::collectFolders( reportsFolder, listFolder, ScanDepth::TopOnly ) == false )
                    return;
                for ( const AbsolutePath& folder : listFolder )
                {
                    if ( StringUtil::startsWith( PathUtil::getFileNamePart( folder.str() ), CrashReportSubsystem::kReportFolderPrefix ) )
                        outListFolder.push_back( folder );
                }
                VectorUtil::sort( outListFolder );
            }

            /** @brief 묶음이 담는 로그 파일 이름입니다. */
            static constexpr const utf8* kLogFileName = "last.log";

            /** @brief 묶음 폴더가 담을 수 있는 파일 이름(묶기가 쓰는 이름)이면 true 입니다. 매니페스트의 `files[].name` 은 이 이름만 받는다. */
            [[nodiscard]] static bool isReportFileName( string_view name )
            {
                for ( const CrashFileType& type : kArrCrashFile )
                {
                    if ( StringUtil::equals( name, type._pReportFileName ) )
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
                if ( FileUtil::tryGetFileStat( path, stat ) == false )
                    return 0;
                const uint64  keepBytes = MathUtil::min( stat._sizeBytes, maxBytes );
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
                        const string name{ PathUtil::getFileNamePart( path.str() ) };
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

    const utf8* CrashReportSubsystem::toString( CrashReportConsent consent )
    {
        return CrashReportSubsystemInternal::kArrConsentName[consent];
    }

    const utf8* CrashReportSubsystem::toString( CrashReportState state )
    {
        return CrashReportSubsystemInternal::kArrStateName[state];
    }

    bool CrashReportSubsystem::parseCrashReportConsent( string_view text, CrashReportConsent& outConsent )
    {
        return CrashReportSubsystemInternal::parseName( CrashReportSubsystemInternal::kArrConsentName, text, outConsent );
    }

    CrashReportSubsystem::CrashReportSubsystem()
        : _crashFolder{}
        , _reportsFolder{}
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
        _reportsFolder    = reportsFolder.join( {} );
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
            if ( Internal::tryGetSessionOfContextFile( PathUtil::getFileNamePart( path.str() ), sessionID ) == false || sessionID == _currentSessionID )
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

        CrashReportManifest manifest;
        manifest._session   = string( sessionID );
        manifest._bundledBy = _currentSessionID;
        FileStat contextStat{};
        if ( FileUtil::tryGetFileStat( contextPath, contextStat, FileStatTarget::FileOrFolder ) )
            manifest._crashTime = contextStat._writeTime / static_cast<uint64>( FileUtil::kFileTimeTicksPerSecond );
        else
            SW_LOG_WARNING_ID( "CrashReport.CrashReportCannotRead", "Crash report: cannot read the time of %# - the bundle carries crashTime 0", contextPath.str() );
        JSONDocument    contextDocument;
        const JSONValue context = contextDocument.makeObject();
        Internal::readContextInto( Internal::readText( contextPath ), context );
        manifest._context._text = context.describe();
        // 자주 보는 칸은 맨 위에 — 받는 쪽 목록 화면이 컨텍스트를 풀지 않고 보인다.
        manifest._reason         = context.get( "reason" ).asString();
        manifest._buildID        = context.get( CrashContextTable::getKeyName( CrashContextKey::BuildID ) ).asString();
        manifest._build          = context.get( CrashContextTable::getKeyName( CrashContextKey::Build ) ).asString();
        manifest._platform       = context.get( CrashContextTable::getKeyName( CrashContextKey::Platform ) ).asString();
        manifest._rhi            = context.get( CrashContextTable::getKeyName( CrashContextKey::RHI ) ).asString();
        manifest._gpu            = context.get( CrashContextTable::getKeyName( CrashContextKey::GPU ) ).asString();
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
        for ( const Internal::CrashFileType& type : Internal::kArrCrashFile )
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
        if ( log.empty() == false && FileUtil::writeFile( reportFolder.join( Internal::kLogFileName ), log ).has_value() )
            Internal::appendFileEntry( files, Internal::kLogFileName, log.size() );
        manifest._files._text  = files.describe();
        CrashReportState state = CrashReportState::Local;
        if ( _consent == CrashReportConsent::Ask )
            state = CrashReportState::AwaitingDecision;
        else if ( _consent == CrashReportConsent::Send )
            state = CrashReportState::Queued;
        manifest._state = CrashReportSubsystem::toString( state );
        if ( Internal::saveManifest( reportFolder, manifest ) == false )
        {
            SW_LOG_WARNING_ID( "CrashReport.CrashReportManifestCould", "Crash report: manifest of '%#' could not be written", reportFolder.c_str() );
            return false;
        }
        for ( const FileWriteTarget& source : listCopiedSource )
        {
            (void)FileUtil::removeFile( source ); // 실패는 removeFile 이 경고로 남긴다. 사본과 매니페스트는 이미 묶음에 있다
        }
        SW_LOG_INFO_ID( "CrashReport.CrashReportBundledSession", "Crash report: bundled session %# (%#) into '%#' - %#", sessionID, manifest._reason, reportFolder.c_str(),
                        CrashReportSubsystem::toString( state ) );
        return true;
    }

    void CrashReportSubsystem::applyConsentToExisting()
    {
        using Internal = CrashReportSubsystemInternal;
        vector<AbsolutePath> listFolder;
        Internal::collectReportFolders( _reportsFolder, listFolder );
        for ( const AbsolutePath& folder : listFolder )
        {
            optional<CrashReportManifest> manifest = Internal::loadManifest( folder );
            if ( manifest.has_value() == false )
                continue;
            const CrashReportState state     = Internal::getState( *manifest );
            CrashReportState       nextState = state;
            const bool             bWaiting  = state == CrashReportState::AwaitingDecision || state == CrashReportState::Queued;
            if ( _consent == CrashReportConsent::Local && bWaiting )
                nextState = CrashReportState::Local; // 철회 — 보내지 않은 것은 기계 안으로
            else if ( _consent == CrashReportConsent::Send && state == CrashReportState::AwaitingDecision )
                nextState = CrashReportState::Queued;
            if ( nextState == state )
                continue;
            manifest->_state = CrashReportSubsystem::toString( nextState );
            (void)Internal::saveManifest( folder, *manifest ); // 못 쓰면 옛 상태로 남아 다음 동기화가 같은 전환을 다시 한다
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
            const optional<CrashReportManifest> manifest = Internal::loadManifest( folder );
            listByTime.push_back( { manifest.has_value() ? manifest->_crashTime : uint64{ 0 }, folder } );
        }
        VectorUtil::sort( listByTime );
        vector<AbsolutePath> listClaimed;
        for ( size_t index = 0; index + kMaxReports < listByTime.size(); ++index )
        {
            // 같은 폴더를 쓰는 다른 프로세스(서버 · 클라이언트를 함께 띄운 실행)도 같은 묶음을 정리한다 — 이름을 옮긴 하나만 지운다. 옮기지 못했으면 남이 지우는 중이거나 읽는 중이다(다음 정리가 다시 본다).
            const AbsolutePath&                      report     = listByTime[index].second;
            const string_view                        reportName = PathUtil::getFileNamePart( report.str() );
            StringBuilder<constant::buffer::kMax256> claimedName;
            claimedName.appendFormat( "removing_%#", reportName );
            const AbsolutePath claimed = report.getParent().join( claimedName.view() );
            if ( FileUtil::renamePath( report, claimed ).has_value() )
                listClaimed.push_back( claimed );
        }
        vector<uint8> listRemoved; // 실패는 removeFolder 가 경고로 남긴다
        (void)engine::PathRemovalUtil::removePaths( listClaimed, engine::PathRemovalType::Folder, listRemoved );
    }

    void CrashReportSubsystem::collectReports( vector<CrashReportSummary>& outListReport ) const
    {
        using Internal = CrashReportSubsystemInternal;
        outListReport.clear();
        vector<AbsolutePath> listFolder;
        Internal::collectReportFolders( _reportsFolder, listFolder );
        for ( const AbsolutePath& folder : listFolder )
        {
            const optional<CrashReportManifest> manifest = Internal::loadManifest( folder );
            if ( manifest.has_value() == false )
                continue; // 사라졌거나 깨진 매니페스트다. 깨진 것은 읽기가 키와 함께 알렸다
            CrashReportSummary summary;
            summary._sessionID = manifest->_session;
            summary._folder    = folder.str();
            summary._reason    = manifest->_reason;
            summary._buildID   = manifest->_buildID;
            summary._crashTime = manifest->_crashTime;
            summary._attempts  = manifest->_attempts;
            summary._state     = Internal::getState( *manifest );
            outListReport.push_back( summary );
        }
        VectorUtil::sort<SortStability::Stable>( outListReport, Internal::CrashTimeLess{} );
    }

    bool CrashReportSubsystem::decide( string_view sessionID, bool bSend )
    {
        using Internal                             = CrashReportSubsystemInternal;
        const AbsolutePath            reportFolder = Internal::makeReportFolderPath( _reportsFolder, sessionID );
        optional<CrashReportManifest> manifest     = Internal::loadManifest( reportFolder );
        if ( manifest.has_value() == false || Internal::getState( *manifest ) != CrashReportState::AwaitingDecision )
            return false;
        manifest->_state = CrashReportSubsystem::toString( bSend ? CrashReportState::Queued : CrashReportState::Declined );
        return Internal::saveManifest( reportFolder, *manifest );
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
        const Process::Command command   = Process::Command::at( _reporterExecutable, { reporterArgument.toString() } );
        const bool             bLaunched = Process::launchDetached( command ).has_value();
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
            const optional<CrashReportManifest> manifest = Internal::loadManifest( folder );
            const bool                          bQueued  = manifest.has_value() && Internal::getState( *manifest ) == CrashReportState::Queued;
            if ( bQueued == false || manifest->_attempts >= kMaxAttempts )
                continue;
            CrashReportPayload report;
            report._folder                = folder.str();
            report._sessionID             = manifest->_session;
            expected<string> manifestText = Internal::makeManifestText( *manifest );
            if ( manifestText.has_value() == false )
            {
                SW_LOG_ERROR_ID( "CrashReportSubsystem.ManifestNotWritable", "Crash report manifest in %# could not be written as JSON: %# - not sent", folder.str(), manifestText.error() );
                continue;
            }
            report._manifest = std::move( *manifestText );
            // 매니페스트는 디스크의 글이다. 묶기가 쓰는 이름만 받고, 링크를 푼 실제 경로도 묶음 폴더 안이어야 읽어 올린다.
            const optional<vector<CrashReportFileEntry>> listFile = Internal::readFileEntries( *manifest, folder.str() );
            if ( listFile.has_value() == false )
                continue; // 깨진 목록은 보내지 않는다(읽기가 알렸다)
            bool bFilesValid = true;
            for ( size_t index = 0; index < listFile->size() && bFilesValid; ++index )
            {
                const string&      name = ( *listFile )[index]._name;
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
            optional<CrashReportManifest> latest = Internal::loadManifest( folder );
            if ( latest.has_value() == false || Internal::getState( *latest ) != CrashReportState::Queued )
            {
                SW_LOG_INFO_ID( "CrashReport.StateChangedDuringUpload", "Crash report in %# left the upload queue while it was being sent - the manifest keeps the new state", folder.str() );
                continue;
            }
            if ( result == TelemetryUploadResult::Sent )
            {
                latest->_state = CrashReportSubsystem::toString( CrashReportState::Sent );
                // 받는 쪽이 덤프를 가졌다. 큰 파일만 지우고 매니페스트 · 글 파일은 "무엇을 보냈나" 로 남긴다.
                // 매니페스트를 Sent 로 쓴 뒤에만 지운다 — 못 쓰면 다음 보내기가 덤프째 다시 보낸다(최소 한 번 전송).
                if ( Internal::saveManifest( folder, *latest ) )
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
            latest->_attempts = manifest->_attempts + 1;
            (void)Internal::saveManifest( folder, *latest ); // 못 쓰면 옛 시도 수로 남아 다음 보내기가 다시 시도한다
        }
        return sentCount;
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
        crashReports.initialize( crashFolder, crashFolder.getParent().join( constant::path::kCrashesFolder ), Process::getSessionID() );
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
