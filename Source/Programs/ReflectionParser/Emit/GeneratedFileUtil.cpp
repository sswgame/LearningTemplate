#include "pch.h"

#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    namespace
    {
        struct GeneratedFileUtilInternal
        {
            /** @brief 스탬프의 "파싱 전에 본 입력의 쓰기 시각" 줄 머리입니다 — `input <시각>`. */
            static constexpr const utf8* kManifestInputTimeKey = "input";
            /** @brief 스탬프의 명령줄 해시 줄 머리입니다 — `args <해시>`. 없는 스탬프는 옛 판이라 최신이 아니다. */
            static constexpr const utf8* kManifestArgsKey = "args";
            /** @brief 의존 줄 머리입니다 — `dep <시각> <경로>`. 스탬프와 공유 의존 목록이 같은 줄을 쓴다. */
            static constexpr const utf8* kManifestDependencyKey = "dep";
            /** @brief 스탬프의 공유 의존 목록 줄 머리입니다 — `deps <해시>`. */
            static constexpr const utf8* kManifestSharedDependencyKey = "deps";
            /** @brief 스탬프의 타입 줄 머리입니다 — `type <정규 이름>`. */
            static constexpr const utf8* kManifestTypeKey = "type";
            /** @brief 스탬프의 스키마 결합형 판정 줄 머리입니다 — `schema <정규 이름> | <정규 문자열 또는 이유>`. */
            static constexpr const utf8* kManifestLayoutSchemaKey = "schema";
            /**
             * @brief 스탬프의 칸 줄 머리입니다 — `pathfield <이름>\t<대상>`.
             * @details 줄 모양이나 담는 칸이 바뀔 때 머리를 바꾼다 — 옛 머리(`assetfield` · `assetfieldkind` · `fieldkind` · `fieldform`)의 스탬프는 모르는 줄이라 다시 파싱한다
             *          (옛 세 열 줄이 최신으로 남지 않게).
             */
            static constexpr const utf8* kManifestAssetFieldKey = "pathfield";
            /** @brief 스탬프의 트레이트 줄 머리입니다 — `flagenum <기반 타입>\t<정규 이름>`. */
            static constexpr const utf8* kManifestFlagEnumKey = "flagenum";
            /** @brief 이번 실행의 시작을 적는 표식 파일 이름입니다(`markRunStart`). */
            static constexpr const utf8* kRunMarkerName = "ReflectionParser.run";

            /**
             * @brief 스탬프에 적은 쓰기 시각을 부호 없는 64 비트로 읽습니다.
             * @details 리눅스(libstdc++)의 파일 시계는 기원이 2174 년이라 지금 시각이 음수이고, 그것을 부호 없이 옮겨 적은 값은 int64 를 넘는다.
             *          `parseInt64` 로 읽으면 리눅스에서 늘 실패한다 — 스탬프가 시각 없는 꼴로 읽혀 매 실행이 모두 다시 파싱하고 depfile 의 의존이 빈다.
             */
            [[nodiscard]] static bool parseWriteTime( string_view text, uint64& outTime )
            {
                return StringUtil::parseUint64( StringUtil::trim( text ), outTime );
            }

            /** @brief `"<키> <나머지>"` 꼴 줄에서 키 뒤의 나머지를 꺼냅니다. 키가 다르면 false. */
            static bool takeKeyedRest( string_view line, string_view key, string_view& outRest )
            {
                const bool bKeyMismatch = line.size() <= key.size() || line.substr( 0, key.size() ) != key || line[key.size()] != ' ';
                if ( bKeyMismatch )
                    return false;
                outRest = line.substr( key.size() + 1 );
                return true;
            }

            /** @brief `dep` 줄의 나머지(`<시각> <경로>`)를 읽어 더합니다. 경로에는 공백이 있을 수 있어 시각 다음의 나머지 전부가 경로다. */
            [[nodiscard]] static bool parseDependency( string_view rest, vector<ManifestDependency>& outListDependency )
            {
                uint64       time{ 0 };
                const size_t space = rest.find( ' ' );
                if ( space == string_view::npos || parseWriteTime( rest.substr( 0, space ), time ) == false )
                    return false;
                outListDependency.push_back( ManifestDependency{ FileUtil::toDiskPath( rest.substr( space + 1 ) ), time } );
                return true;
            }

            /** @brief 의존마다 `dep` 줄을 씁니다. */
            static void appendDependencyLines( StringBuilder<constant::buffer::kMax4096>& outText, const vector<ManifestDependency>& listDependency )
            {
                for ( const ManifestDependency& dependency : listDependency )
                {
                    outText.appendFormat( "%# %# %#\n", kManifestDependencyKey, dependency._writeTime, dependency._path.str() );
                }
            }

            /** @brief 공유 의존 목록의 글을 읽습니다(`dep` 줄뿐). 다른 줄이 있으면 false. */
            [[nodiscard]] static bool parseDependencyList( string_view text, vector<ManifestDependency>& outListDependency )
            {
                size_t      cursor = 0;
                string_view line;
                string_view rest;
                while ( StringUtil::takeLine( text, cursor, line ) )
                {
                    if ( takeKeyedRest( StringUtil::trim( line ), kManifestDependencyKey, rest ) == false || parseDependency( rest, outListDependency ) == false )
                        return false;
                }
                return true;
            }

            /** @brief 스탬프 글을 읽습니다(`GeneratedManifest` 의 줄 꼴). 시각이 없거나 모르는 줄이 있으면 false. */
            [[nodiscard]] static bool parseManifest( string_view text, GeneratedManifest& outRecord )
            {
                size_t      cursor = 0;
                string_view rawLine;
                bool        bHasInput = false;
                bool        bHasArgs  = false;
                for ( uint32 lineIndex = 0; StringUtil::takeLine( text, cursor, rawLine ); ++lineIndex )
                {
                    const string_view line = StringUtil::trim( rawLine );
                    if ( lineIndex == 0 )
                    {
                        outRecord._sourcePath = FileUtil::toDiskPath( line );
                        continue;
                    }
                    if ( line.empty() )
                        continue;
                    string_view rest;
                    uint64      time{ 0 };
                    if ( takeKeyedRest( line, kManifestInputTimeKey, rest ) )
                    {
                        bHasInput                 = parseWriteTime( rest, time );
                        outRecord._inputWriteTime = time;
                    }
                    else if ( takeKeyedRest( line, kManifestArgsKey, rest ) )
                    {
                        bHasArgs = StringUtil::parseUint64( StringUtil::trim( rest ), outRecord._argsHash );
                    }
                    else if ( takeKeyedRest( line, kManifestDependencyKey, rest ) )
                    {
                        if ( parseDependency( rest, outRecord._listDependency ) == false )
                            return false;
                    }
                    else if ( takeKeyedRest( line, kManifestSharedDependencyKey, rest ) )
                    {
                        uint64 listHash{ 0 };
                        if ( Hash::tryParseText( rest, listHash ) == false )
                            return false;
                        outRecord._listSharedDependency.push_back( listHash );
                    }
                    else if ( takeKeyedRest( line, kManifestTypeKey, rest ) )
                    {
                        outRecord._listTypeLine.emplace_back( rest );
                    }
                    else if ( takeKeyedRest( line, kManifestLayoutSchemaKey, rest ) )
                    {
                        outRecord._listLayoutSchema.emplace_back( rest );
                    }
                    else if ( takeKeyedRest( line, kManifestAssetFieldKey, rest ) )
                    {
                        outRecord._listAssetProperty.emplace_back( rest );
                    }
                    else if ( takeKeyedRest( line, kManifestFlagEnumKey, rest ) )
                    {
                        outRecord._listFlagEnum.emplace_back( rest );
                    }
                    else
                    {
                        // 모르는 줄은 다른 판의 파서가 쓴 스탬프다 - 최신으로 보지 않는다(다시 만든다).
                        return false;
                    }
                }
                return bHasInput && bHasArgs;
            }

            /**
             * @brief 출력 디렉터리 + 입력 이름(확장자를 뺀 것) + @p extension 으로 헤더 입력의 산출물 경로를 만듭니다.
             * @note PathUtil::normalizePath 는 Windows 에서 소문자로 바꾸므로, CMake OUTPUT 과 맞추려고 쓰지 않습니다.
             */
            static AbsolutePath makeGeneratedPath( const AbsolutePath& outputDir, const AbsolutePath& sourceFilePath, const string_view extension )
            {
                string fileName{ PathUtil::removeExtension( PathUtil::getFileNamePart( sourceFilePath.str() ) ) };
                fileName += extension;
                return outputDir.join( fileName );
            }

            /** @brief C++ 문자열 리터럴에 넣을 수 있도록 특수문자를 이스케이프합니다. */
            static string escapeCppString( const string_view value )
            {
                StringBuilder<constant::buffer::kMax1024> escaped;
                for ( utf8 c : value )
                {
                    switch ( c )
                    {
                        case '\\':
                        {
                            escaped.append( "\\\\" );
                            break;
                        }
                        case '"':
                        {
                            escaped.append( "\\\"" );
                            break;
                        }
                        case '\n':
                        {
                            escaped.append( "\\n" );
                            break;
                        }
                        case '\r':
                        {
                            escaped.append( "\\r" );
                            break;
                        }
                        case '\t':
                        {
                            escaped.append( "\\t" );
                            break;
                        }
                        default:
                        {
                            escaped.append( c );
                            break;
                        }
                    }
                }
                return escaped.toString();
            }

            /** @brief 산출물을 정하는 명령줄(입력 목록 · 출력 폴더 · `--dump` · `--depfile` 을 뺀 모두)과 libclang 판(`clang_getClangVersion`)의 해시입니다. 순서도 본다(`--include` 순서는 찾는 순서다). */
            static uint64 makeArgsHash( const ParserParams& params, string_view libclangVersion )
            {
                Hasher hasher;
                hasher.add( params._moduleName, TextCase::Exact ).add( params._bModuleLocal ).add( params._bBelowEngine );
                hasher.add( params._configPath.str(), TextCase::Exact ).add( params._sharedPCHPath.str(), TextCase::Exact );
                // libclang 판이 바뀌면(LLVM 올림) 같은 헤더도 AST · 형식 철자가 달라질 수 있다 — 파서 실행 파일 시각만으로는 공유 라이브러리 교체를 모른다.
                hasher.add( libclangVersion, TextCase::Exact );
                // 목록은 개수부터 섞는다 — 인자가 다른 목록으로 옮겨 가도(`--include X` → `--target-arg X`) 같은 해시가 되지 않게.
                hasher.addEach( params._listIncludePath, TextCase::Exact ).addEach( params._listTargetFlag, TextCase::Exact ).addEach( params._listTargetArgument, TextCase::Exact );
                return hasher.finish();
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    GeneratedPaths GeneratedPaths::make( const AbsolutePath& outputDir, const AbsolutePath& intermediateDir, const AbsolutePath& inputFile )
    {
        GeneratedPaths paths;
        if ( PathUtil::hasExtension( inputFile.str(), "cpp" ) )
        {
            // 이름에 확장자를 남긴다. `Foo.h` 와 `Foo.cpp` 가 함께 리플렉션 입력일 수 있다(`Foo.gen.cpp` 와 `Foo.cpp.gen.inl`).
            StringBuilder<constant::buffer::kMax256> fileName;
            fileName.appendFormat( "%#%#", PathUtil::getFileNamePart( inputFile.str() ), sw::config::kExtReflectionGenInline );
            paths._cppPath      = outputDir.join( fileName.view() );
            paths._manifestPath = intermediateDir.join( fileName.view() ).appendSuffix( sw::config::kExtReflectionManifest );
            return paths;
        }
        paths._cppPath            = GeneratedFileUtilInternal::makeGeneratedPath( outputDir, inputFile, sw::config::kExtReflectionGenCpp );
        paths._editorMetadataPath = GeneratedFileUtilInternal::makeGeneratedPath( outputDir, inputFile, sw::config::kExtReflectionGenMetaCpp );
        paths._manifestPath       = intermediateDir.join( PathUtil::getFileNamePart( paths._cppPath.str() ) ).appendSuffix( sw::config::kExtReflectionManifest );
        return paths;
    }

    bool GeneratedFileUtil::writeIfChanged( const AbsolutePath& path, const string_view content )
    {
        string     existingContent;
        const bool bContentUnchanged =
            FileUtil::readOptionalTextFile( path, existingContent ) == ReadResult::Read && existingContent.empty() == false && string_view( existingContent ) == content;
        if ( bContentUnchanged )
            return true;

        if ( FileUtil::writeFile( path, content ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "GeneratedFiles.FailedWrite", "Failed to write %#", path.str() );
            return false;
        }
        SW_LOG_TRACE_ID( "GeneratedFiles.Generated", "Generated  : %#", path.str() );
        return true;
    }

    bool GeneratedFileUtil::writeIfChanged( const AbsolutePath& path, const vector<string>& listLine )
    {
        StringBuilder<constant::buffer::kMax8192> text;
        for ( const string& line : listLine )
        {
            text.append( line );
            text.append( '\n' );
        }
        return writeIfChanged( path, text.view() );
    }

    bool GeneratedManifest::write( const AbsolutePath& manifestPath ) const
    {
        StringBuilder<constant::buffer::kMax4096> manifestText;
        manifestText.appendFormat( "%#\n%# %#\n%# %#\n", _sourcePath.str(), GeneratedFileUtilInternal::kManifestInputTimeKey, _inputWriteTime, GeneratedFileUtilInternal::kManifestArgsKey,
                                   _argsHash );
        for ( const string& flagEnum : _listFlagEnum )
        {
            manifestText.appendFormat( "%# %#\n", GeneratedFileUtilInternal::kManifestFlagEnumKey, flagEnum );
        }
        for ( const string& typeLine : _listTypeLine )
        {
            manifestText.appendFormat( "%# %#\n", GeneratedFileUtilInternal::kManifestTypeKey, typeLine );
        }
        for ( const string& schemaLine : _listLayoutSchema )
        {
            manifestText.appendFormat( "%# %#\n", GeneratedFileUtilInternal::kManifestLayoutSchemaKey, schemaLine );
        }
        for ( const string& assetField : _listAssetProperty )
        {
            manifestText.appendFormat( "%# %#\n", GeneratedFileUtilInternal::kManifestAssetFieldKey, assetField );
        }
        for ( const uint64 listHash : _listSharedDependency )
        {
            manifestText.appendFormat( "%# %#\n", GeneratedFileUtilInternal::kManifestSharedDependencyKey, HexUtil::encodeUint64( listHash ) );
        }
        GeneratedFileUtilInternal::appendDependencyLines( manifestText, _listDependency );
        if ( FileUtil::writeFile( manifestPath, manifestText.view() ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "GeneratedFiles.FailedWrite", "Failed to write %#", manifestPath.str() );
            return false;
        }
        return true;
    }

    uint64 GeneratedFileUtil::getWriteTime( const AbsolutePath& path )
    {
        // 초 단위 시각은 생성 직후 같은 초에 고친 편집을 "최신" 으로 본다. 파일끼리 선후만 비교하므로 플랫폼 단위 그대로의 `tryGetFileStat` 시각을 쓴다.
        FileStat fileStat;
        if ( path.empty() || FileUtil::tryGetFileStat( path, fileStat ) == false )
            return 0;
        return fileStat._writeTime;
    }

    bool GeneratedManifest::read( const AbsolutePath& manifestPath, GeneratedManifest& outManifest )
    {
        outManifest = GeneratedManifest{};
        string manifestText;
        if ( FileUtil::readOptionalTextFile( manifestPath, manifestText ) != ReadResult::Read )
            return false;
        return GeneratedFileUtilInternal::parseManifest( manifestText, outManifest );
    }

    uint64 GeneratedFileUtil::markRunStart( const AbsolutePath& intermediateDir )
    {
        const AbsolutePath markerPath = intermediateDir.join( GeneratedFileUtilInternal::kRunMarkerName );
        if ( FileUtil::writeFile( markerPath, "ReflectionParser run marker - its write time is the start of the last run\n" ).has_value() == false )
            return 0;
        return GeneratedFileUtil::getWriteTime( markerPath );
    }

    SharedDependencyStore::SharedDependencyStore( AbsolutePath intermediateDir )
        : _intermediateDir{ std::move( intermediateDir ) }
        , _listMutex{}
        , _mapHashToList{}
    {
    }

    AbsolutePath SharedDependencyStore::makeListPath( const uint64 listHash ) const
    {
        return _intermediateDir.join( HexUtil::encodeUint64( listHash ) ).appendSuffix( kExtension );
    }

    optional<uint64> SharedDependencyStore::write( const vector<ManifestDependency>& listDependency ) const
    {
        StringBuilder<constant::buffer::kMax4096> text;
        GeneratedFileUtilInternal::appendDependencyLines( text, listDependency );
        const uint64 listHash = Hash::compute( text.view(), TextCase::Exact );
        if ( GeneratedFileUtil::writeIfChanged( makeListPath( listHash ), text.view() ) == false )
            return nullopt;
        unique_ptr<vector<ManifestDependency>> pList = make_unique<vector<ManifestDependency>>( listDependency );
        scoped_lock<mutex>                     guard( _listMutex );
        _mapHashToList.insert_or_assign( listHash, std::move( pList ) );
        return listHash;
    }

    const vector<ManifestDependency>* SharedDependencyStore::find( const uint64 listHash ) const
    {
        {
            scoped_lock<mutex> guard( _listMutex );
            const auto         cacheIt = _mapHashToList.find( listHash );
            if ( cacheIt != _mapHashToList.end() )
                return cacheIt->second.get();
        }
        // 파일은 잠금 밖에서 읽는다(읽기 실패가 로그를 남긴다).
        string                                 text;
        vector<ManifestDependency>             listDependency;
        const bool                             bValid = FileUtil::readOptionalTextFile( makeListPath( listHash ), text ) == ReadResult::Read && Hash::compute( text, TextCase::Exact ) == listHash &&
                                                        GeneratedFileUtilInternal::parseDependencyList( text, listDependency );
        unique_ptr<vector<ManifestDependency>> pList  = bValid ? make_unique<vector<ManifestDependency>>( std::move( listDependency ) ) : nullptr;
        scoped_lock<mutex>                     guard( _listMutex );
        return _mapHashToList.try_emplace( listHash, std::move( pList ) ).first->second.get();
    }

    void SharedDependencyStore::removeUnreferenced( const unordered_set<uint64>& uniqueReferencedHash ) const
    {
        vector<AbsolutePath> listFile;
        if ( FileUtil::collectFiles( _intermediateDir, kExtension, listFile, ScanDepth::TopOnly ) == false )
            return; // 못 훑었으면 남겨 둔다. 가리키는 스탬프가 없는 목록은 아무도 읽지 않는다
        for ( const AbsolutePath& file : listFile )
        {
            uint64     listHash{ 0 };
            const bool bReferenced = Hash::tryParseText( PathUtil::removeExtension( PathUtil::getFileNamePart( file.str() ) ), listHash ) && uniqueReferencedHash.count( listHash ) != 0;
            if ( bReferenced == false )
                (void)FileUtil::removeFile( file ); // 까닭은 removeFile 이 남긴다. 남아도 읽는 곳이 없다
        }
    }

    IncrementalCheck::IncrementalCheck( const ParserParams& params, const ParserConfig& config, const string_view libclangVersion, const SharedDependencyStore& sharedDependency )
        : _pSharedDependency{ &sharedDependency }
        , _newestToolWriteTime{ 0 }
        , _argsHash{ GeneratedFileUtilInternal::makeArgsHash( params, libclangVersion ) }
        , _mapSharedListToUpToDate{}
    {
        vector<AbsolutePath> listToolFile;
        // 생성 글의 골격과 내장 표(`ReflectBuiltins.xxx`)도 파서 실행 파일 안에 있다 — 실행 파일 시각이 그 변경을 덮는다.
        listToolFile.push_back( FileUtil::getExecutablePath() );
        for ( const AbsolutePath& configFile : config._listLoadedFile )
        {
            listToolFile.push_back( configFile );
        }
        for ( const AbsolutePath& toolFile : listToolFile )
        {
            _newestToolWriteTime = MathUtil::max( _newestToolWriteTime, GeneratedFileUtil::getWriteTime( toolFile ) );
        }
    }

    bool IncrementalCheck::isUpToDate( const AbsolutePath& inputFile, const GeneratedPaths& paths, const GeneratedManifest* pManifest ) const
    {
        const uint64 manifestTime     = pManifest != nullptr ? GeneratedFileUtil::getWriteTime( paths._manifestPath ) : 0;
        const bool   bManifestMissing = manifestTime == 0 || FileUtil::exists( paths._cppPath ) == false ||
                                        ( paths.isInline() == false && FileUtil::exists( paths._editorMetadataPath ) == false );
        if ( bManifestMissing )
            return false;

        // 스탬프 파일의 시각은 도구가 더 새로운지만 가린다. 입력은 스탬프에 적힌 "파싱 전에 본 시각" 과 같은지로 본다(아래).
        const uint64 inputTime = GeneratedFileUtil::getWriteTime( inputFile );
        if ( inputTime == 0 || manifestTime < _newestToolWriteTime )
            return false;

        // 자리 표시자는 따로 알아보지 않는다 - CMake 가 자리 표시자를 심을 때 스탬프를 지우므로 위에서 "스탬프 없음" 으로 걸린다(생성 글을 읽어 추측하지 않는다).

        // 헤더를 옮기기만 하면 내용도 시각도 그대로라 시각 비교는 "최신" 이라고 답한다. 그런데 .gen.cpp 는 원본을 절대
        // 경로로 #include 하므로 그대로 두면 없는 경로를 가리켜 빌드가 깨진다. 스탬프에 적힌 원본 경로를 대조해 이동을 잡는다.
        // 시각을 읽지 못하는 스탬프는 최신이 아니다 — 다시 만든다.
        const GeneratedManifest& record = *pManifest;
        if ( ( record._sourcePath == inputFile ) == false )
            return false;
        // 명령줄이 바뀌었으면(`--module` · `-D…` · `--include`) 파일 시각이 그대로여도 산출물이 달라진다.
        if ( record._argsHash != _argsHash )
            return false;
        // 같아야 최신이다. 파싱하는 동안 저장한 편집은 스탬프보다 오래된 시각을 가질 수 있다 — 크고 작음이 아니라 같음으로 본다.
        if ( record._inputWriteTime != inputTime )
            return false;
        // include 한 헤더도 같아야 한다. 묶음의 입력 수백 개가 같은 목록을 가리키므로 공유 목록은 한 번만 견준다.
        for ( const uint64 listHash : record._listSharedDependency )
        {
            if ( isSharedListUpToDate( listHash ) == false )
                return false;
        }
        return hasSameWriteTimes( record._listDependency );
    }

    bool IncrementalCheck::hasSameWriteTimes( const vector<ManifestDependency>& listDependency ) const
    {
        for ( const ManifestDependency& dependency : listDependency )
        {
            if ( dependency._writeTime == 0 || getDependencyWriteTime( dependency._path ) != dependency._writeTime )
                return false;
        }
        return true;
    }

    bool IncrementalCheck::isSharedListUpToDate( const uint64 listHash ) const
    {
        const auto [iter, bInserted] = _mapSharedListToUpToDate.try_emplace( listHash, false );
        if ( bInserted )
        {
            const vector<ManifestDependency>* pListDependency = _pSharedDependency->find( listHash );
            iter->second                                      = pListDependency != nullptr && hasSameWriteTimes( *pListDependency );
        }
        return iter->second;
    }

    uint64 IncrementalCheck::getDependencyWriteTime( const AbsolutePath& path ) const
    {
        {
            scoped_lock<mutex> guard( _dependencyTimeMutex );
            const auto         cacheIt = _mapDependencyWriteTime.find( path.str() );
            if ( cacheIt != _mapDependencyWriteTime.end() )
                return cacheIt->second;
        }
        const uint64 writeTime = GeneratedFileUtil::getWriteTime( path );
        if ( writeTime != 0 )
        {
            scoped_lock<mutex> guard( _dependencyTimeMutex );
            _mapDependencyWriteTime.emplace( path.str(), writeTime );
        }
        return writeTime;
    }
} // namespace sw

namespace sw
{
    CodeEmit::CodeEmit( CodeEmitBuffer& outBuffer ) noexcept
        : _out{ outBuffer }
        , _indent{ 0 }
    {
    }

    CodeEmit& CodeEmit::push( int32 levels )
    {
        _indent = static_cast<uint8>( _indent + static_cast<uint8>( levels ) );
        return *this;
    }

    CodeEmit& CodeEmit::pop( int32 levels )
    {
        _indent = static_cast<uint8>( ( _indent > levels ) ? ( _indent - levels ) : 0 );
        return *this;
    }

    CodeEmit& CodeEmit::blank()
    {
        _out.append( '\n' );
        return *this;
    }

    CodeEmit& CodeEmit::line( const string_view text )
    {
        writeIndent();
        _out.append( text );
        _out.append( '\n' );
        return *this;
    }

    string CodeEmit::quoted( const string_view value )
    {
        StringBuilder<constant::buffer::kMax1024> b;
        b.appendFormat( "\"%#\"", GeneratedFileUtilInternal::escapeCppString( value ) );
        return b.toString();
    }

    string CodeEmit::floatLiteral( const float32 value )
    {
        StringBuilder<constant::buffer::kMax64> literal;
        literal.append( floatText( static_cast<float64>( value ) ) );
        if ( literal.view().find_first_of( ".eE" ) == string_view::npos )
            literal.append( ".0" );
        literal.append( 'f' );
        return literal.toString();
    }

    string CodeEmit::floatText( const float64 value )
    {
        utf8 arrBuffer[constant::buffer::kMax64]{};
        if ( formatstring( arrBuffer, sizeof( arrBuffer ), "%.9g", value ).isTruncated() ) // 잘린 수는 다른 상수를 만든다
            SW_LOW_LEVEL_FATAL( "float literal does not fit %u bytes", static_cast<uint32>( sizeof( arrBuffer ) ) );
        return string( arrBuffer );
    }

    void CodeEmit::textTable( const string_view tableName, const vector<string>& listText )
    {
        StringBuilder<constant::buffer::kMax256> texts;
        for ( const string& text : listText )
        {
            texts.append( texts.size() > 0 ? ", " : "" );
            texts.append( quoted( text ) );
        }
        linef( "static constexpr const ::utf8* %#[] = { %# };", tableName, texts.view() );
    }

    string CodeEmit::flagExpr( const vector<string>& listFlag, const utf8* pFlagEnum )
    {
        StringBuilder<constant::buffer::kMax256> b;
        for ( const string& flag : listFlag )
        {
            b.appendFormat( "%#%#::%#", b.size() > 0 ? " | " : "", pFlagEnum, flag );
        }
        if ( listFlag.empty() )
            b.appendFormat( "%#::None", pFlagEnum );
        return b.toString();
    }

    string CodeEmit::enumeratorExpr( const string_view qualifiedEnumName, const string_view enumeratorName )
    {
        StringBuilder<constant::buffer::kMax128> b;
        b.appendFormat( "%#::%#", qualifiedEnumName, enumeratorName );
        return b.toString();
    }

    string CodeEmit::cellList( std::initializer_list<pair<string, string_view>> listCell )
    {
        size_t count = listCell.size();
        while ( count > 0 && string_view( ( listCell.begin() + ( count - 1 ) )->first ) == ( listCell.begin() + ( count - 1 ) )->second )
        {
            --count;
        }
        StringBuilder<constant::buffer::kMax512> b;
        for ( size_t index = 0; index < count; ++index )
        {
            b.append( index > 0 ? ", " : "" );
            b.append( ( listCell.begin() + index )->first );
        }
        return b.toString();
    }

    string CodeEmit::sanitizeIdentifier( string_view fullyQualifiedName )
    {
        const vector<string_view> listPart = TypeSpelling::splitScopes( fullyQualifiedName );
        string                    result;
        for ( size_t partIndex = 0; partIndex < listPart.size(); ++partIndex )
        {
            if ( partIndex > 0 )
                result.push_back( '_' ); // `::` 하나가 `_` 하나다
            result.append( listPart[partIndex].data(), listPart[partIndex].size() );
        }
        for ( utf8& c : result )
        {
            if ( CharUtil::isIdentifierChar( c ) == false )
                c = '_';
        }
        return result;
    }

    vector<string> CodeEmit::makeAliasList( const vector<string>& listAlias, const string& canonical )
    {
        vector<string> listResult;
        for ( const string& alias : listAlias )
        {
            if ( alias.empty() == false && alias != canonical )
                listResult.push_back( alias );
        }
        return listResult;
    }

    string CodeEmit::makeDescProviderKey( const bool bHidden, const bool bEnum, const string& typeIdentifier, const string& fullyQualifiedName, string& outKeyDeclaration )
    {
        outKeyDeclaration.clear();
        if ( bHidden == false )
            return fullyQualifiedName;
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( "\t// %# 는 숨은 중첩 형식이다 — 특수화 열쇠로 이름을 대신한다\n\tstruct ", fullyQualifiedName );
        const uint32 keyStart = builder.size();
        builder.appendFormat( "DescProviderKey_%#", typeIdentifier );
        const uint32 keyLength = builder.size() - keyStart;
        if ( bEnum )
            builder.appendFormat( "\n\t{\n\t\tfriend constexpr auto revealHiddenEnum( DescProviderKey_%# );\n\t};\n", typeIdentifier );
        else
            builder.append( ";\n" );
        // 열쇠 이름은 선언 글 안의 한 토막이다 — 버퍼가 다 자란 뒤에 잘라 낸다.
        outKeyDeclaration = builder.toString();
        return string( builder.view().substr( keyStart, keyLength ) );
    }

    void CodeEmit::writeIndent()
    {
        for ( uint8 indentIndex = 0; indentIndex < _indent; ++indentIndex )
        {
            _out.append( '\t' );
        }
    }
} // namespace sw
