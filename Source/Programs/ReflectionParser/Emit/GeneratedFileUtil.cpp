#include "pch.h"

#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"

#include "Core/File/FileUtil.h"
#include "Core/Hash/LocalHash.h"
#include "Core/Hash/StableHash.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"
#include "Programs/ReflectionParser/Config/ParserOptions.h"
#include "Programs/ReflectionParser/TypeMap/TypeSpelling.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    namespace
    {
        struct GeneratedFilesInternal
        {
            /** @brief 스탬프의 "파싱 전에 본 입력의 쓰기 시각" 줄 머리입니다 — `input <시각>`. */
            static constexpr const utf8* kManifestInputTimeKey = "input";
            /** @brief 스탬프의 명령줄 해시 줄 머리입니다 — `args <해시>`. 없는 스탬프는 옛 판이라 최신이 아니다. */
            static constexpr const utf8* kManifestArgsKey = "args";
            /** @brief 스탬프의 의존 줄 머리입니다 — `dep <시각> <경로>`. */
            static constexpr const utf8* kManifestDependencyKey = "dep";
            /** @brief 스탬프의 타입 줄 머리입니다 — `type <FQN>`. */
            static constexpr const utf8* kManifestTypeKey = "type";
            /** @brief 스탬프의 스키마 결합형 판정 줄 머리입니다 — `schema <FQN> | <정규 문자열 또는 이유>`. */
            static constexpr const utf8* kManifestLayoutSchemaKey = "schema";
            /**
             * @brief 스탬프의 칸 줄 머리입니다 — `pathfield <이름>\t<대상>`.
             * @details 줄 모양이나 담는 칸이 바뀔 때 머리를 바꾼다 — 옛 머리(`assetfield` · `assetfieldkind` · `fieldkind` · `fieldform`)의 스탬프는 모르는 줄이라 다시 파싱한다
             *          (옛 세 열 줄이 최신으로 남지 않게).
             */
            static constexpr const utf8* kManifestAssetFieldKey = "pathfield";
            /** @brief ENUM(Flags) 가 있는 입력의 스탬프에만 있는 줄입니다. */
            static constexpr const utf8* kManifestBitFlagLine = "flags";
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

            /**
             * @brief 스탬프 글을 읽습니다(`GeneratedManifest` 의 줄 꼴). 시각이 없거나 모르는 줄이 있으면 false.
             * @details 경로에는 공백이 있을 수 있어 `dep` 줄은 시각 다음의 나머지 전부가 경로다.
             */
            [[nodiscard]] static bool parseManifest( string_view text, GeneratedManifest& outRecord )
            {
                size_t lineStart = 0;
                bool   bHasInput = false;
                bool   bHasArgs  = false;
                for ( uint32 lineIndex = 0; lineStart <= text.size(); ++lineIndex )
                {
                    const size_t      lineEnd = text.find( '\n', lineStart );
                    const string_view line    = StringUtil::trim( text.substr( lineStart, lineEnd == string_view::npos ? string_view::npos : lineEnd - lineStart ) );
                    lineStart                 = lineEnd == string_view::npos ? text.size() + 1 : lineEnd + 1;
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
                        const size_t space = rest.find( ' ' );
                        if ( space == string_view::npos || parseWriteTime( rest.substr( 0, space ), time ) == false )
                            return false;
                        outRecord._listDependency.push_back( ManifestDependency{ FileUtil::toDiskPath( rest.substr( space + 1 ) ), time } );
                    }
                    else if ( takeKeyedRest( line, kManifestTypeKey, rest ) )
                    {
                        outRecord._listTypeFqn.emplace_back( rest );
                    }
                    else if ( takeKeyedRest( line, kManifestLayoutSchemaKey, rest ) )
                    {
                        outRecord._listLayoutSchema.emplace_back( rest );
                    }
                    else if ( takeKeyedRest( line, kManifestAssetFieldKey, rest ) )
                    {
                        outRecord._listAssetField.emplace_back( rest );
                    }
                    else if ( line == kManifestBitFlagLine )
                    {
                        outRecord._bHasBitFlagEnum = true;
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
             * @note PathText::normalizePath 는 Windows 에서 소문자로 바꾸므로, CMake OUTPUT 과 맞추려고 쓰지 않습니다.
             */
            static AbsolutePath makeGeneratedPath( const AbsolutePath& outputDir, const AbsolutePath& sourceFilePath, const string_view extension )
            {
                string fileName = PathText::removeExtension( PathText::getFileNamePart( sourceFilePath.str() ) );
                fileName += extension;
                return outputDir.join( fileName );
            }

            /** @brief @p hash 에 글 하나를 섞습니다. 길이도 섞어 `"ab","c"` 와 `"a","bc"` 가 갈리게 한다. */
            [[nodiscard]] static uint64 combineText( uint64 hash, string_view text )
            {
                hash = LocalHash::combine( hash, static_cast<uint64>( text.size() ) );
                return LocalHash::combine( hash, HashUtil::computeStringHash64( text, false ) );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    GeneratedPaths GeneratedPaths::make( const AbsolutePath& outputDir, const AbsolutePath& inputFile )
    {
        GeneratedPaths paths;
        if ( PathText::hasExtension( inputFile.str(), "cpp" ) )
        {
            // 이름에 확장자를 남긴다. `Foo.h` 와 `Foo.cpp` 가 함께 리플렉션 입력일 수 있다(`Foo.gen.cpp` 와 `Foo.cpp.gen.inl`).
            StringBuilder<constant::buffer::kMax256> fileName;
            fileName.appendFormat( "%#%#", PathText::getFileNamePart( inputFile.str() ), sw::config::kExtReflectionGenInline );
            paths._cppPath      = outputDir.join( fileName.view() );
            paths._manifestPath = paths._cppPath.appendSuffix( sw::config::kExtReflectionManifest );
            return paths;
        }
        paths._cppPath            = GeneratedFilesInternal::makeGeneratedPath( outputDir, inputFile, sw::config::kExtReflectionGenCpp );
        paths._headerPath         = GeneratedFilesInternal::makeGeneratedPath( outputDir, inputFile, sw::config::kExtReflectionGenHeader );
        paths._editorMetadataPath = GeneratedFilesInternal::makeGeneratedPath( outputDir, inputFile, sw::config::kExtReflectionGenMetaCpp );
        paths._manifestPath       = paths._cppPath.appendSuffix( sw::config::kExtReflectionManifest );
        return paths;
    }

    bool GeneratedFileUtil::writeIfChanged( const AbsolutePath& path, const string_view content )
    {
        string     existingContent;
        const bool bContentUnchanged =
            FileUtil::readOptionalTextFile( path, existingContent ) == ReadResult::Read && existingContent.empty() == false && string_view( existingContent ) == content;
        if ( bContentUnchanged )
            return true;

        if ( FileUtil::writeTextFile( path, content ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "GeneratedFiles.FailedWrite", "Failed to write %#", path.str() );
            return false;
        }
        SW_LOG_TRACE_ID( "GeneratedFiles.Generated", "Generated  : %#", path.str() );
        return true;
    }

    bool GeneratedFileUtil::writeLinesIfChanged( const AbsolutePath& path, const vector<string>& listLine )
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
        manifestText.appendFormat( "%#\n%# %#\n%# %#\n", _sourcePath.str(), GeneratedFilesInternal::kManifestInputTimeKey, _inputWriteTime, GeneratedFilesInternal::kManifestArgsKey,
                                   _argsHash );
        if ( _bHasBitFlagEnum )
            manifestText.appendFormat( "%#\n", GeneratedFilesInternal::kManifestBitFlagLine );
        for ( const string& typeFqn : _listTypeFqn )
        {
            manifestText.appendFormat( "%# %#\n", GeneratedFilesInternal::kManifestTypeKey, typeFqn );
        }
        for ( const string& schemaLine : _listLayoutSchema )
        {
            manifestText.appendFormat( "%# %#\n", GeneratedFilesInternal::kManifestLayoutSchemaKey, schemaLine );
        }
        for ( const string& assetField : _listAssetField )
        {
            manifestText.appendFormat( "%# %#\n", GeneratedFilesInternal::kManifestAssetFieldKey, assetField );
        }
        for ( const ManifestDependency& dependency : _listDependency )
        {
            manifestText.appendFormat( "%# %# %#\n", GeneratedFilesInternal::kManifestDependencyKey, dependency._writeTime, dependency._path.str() );
        }
        if ( FileUtil::writeTextFile( manifestPath, manifestText.view() ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "GeneratedFiles.FailedWrite", "Failed to write %#", manifestPath.str() );
            return false;
        }
        return true;
    }

    uint64 GeneratedFileUtil::getWriteTime( const AbsolutePath& path )
    {
        // `getFileTimestamp` 는 초 단위라 생성 직후 같은 초에 고친 편집을 "최신" 으로 본다. 파일끼리 선후만 비교하므로 플랫폼 단위 그대로의 `getFileStat` 시각을 쓴다.
        FileStat fileStat;
        if ( path.empty() || FileUtil::getFileStat( path, fileStat ) == false )
            return 0;
        return fileStat._writeTime;
    }

    bool GeneratedManifest::read( const AbsolutePath& manifestPath, GeneratedManifest& outManifest )
    {
        outManifest = GeneratedManifest{};
        string manifestText;
        if ( FileUtil::readOptionalTextFile( manifestPath, manifestText ) != ReadResult::Read )
            return false;
        return GeneratedFilesInternal::parseManifest( manifestText, outManifest );
    }

    uint64 GeneratedFileUtil::markRunStart( const AbsolutePath& outputDir )
    {
        const AbsolutePath markerPath = outputDir.join( GeneratedFilesInternal::kRunMarkerName );
        if ( FileUtil::writeTextFile( markerPath, "ReflectionParser run marker - its write time is the start of the last run\n" ).has_value() == false )
            return 0;
        return GeneratedFileUtil::getWriteTime( markerPath );
    }

    uint64 IncrementalCheck::makeArgsHash( const ParserOptions& options, const string_view libclangVersion )
    {
        using Internal = GeneratedFilesInternal;
        uint64 hash    = 0;
        hash           = Internal::combineText( hash, options._moduleName );
        hash           = LocalHash::combine( hash, options._bModuleLocal ? 1u : 0u );
        hash           = Internal::combineText( hash, options._builtinsPath.str() );
        hash           = Internal::combineText( hash, options._configPath.str() );
        hash           = Internal::combineText( hash, options._emitTemplatesDir.str() );
        // libclang 판이 바뀌면(LLVM 올림) 같은 헤더도 AST · 형식 철자가 달라질 수 있다 — 파서 실행 파일 시각만으로는 공유 라이브러리 교체를 모른다.
        hash = Internal::combineText( hash, libclangVersion );
        // 목록은 개수부터 섞는다 — 인자가 다른 목록으로 옮겨 가도(`--include X` → `--target-arg X`) 같은 해시가 되지 않게.
        hash = LocalHash::combine( hash, static_cast<uint64>( options._listIncludePath.size() ) );
        for ( const string& includePath : options._listIncludePath )
        {
            hash = Internal::combineText( hash, includePath );
        }
        hash = LocalHash::combine( hash, static_cast<uint64>( options._listTargetOption.size() ) );
        for ( const string& targetOption : options._listTargetOption )
        {
            hash = Internal::combineText( hash, targetOption );
        }
        hash = LocalHash::combine( hash, static_cast<uint64>( options._listTargetArg.size() ) );
        for ( const string& targetArg : options._listTargetArg )
        {
            hash = Internal::combineText( hash, targetArg );
        }
        return hash;
    }

    IncrementalCheck::IncrementalCheck( const ParserOptions& options, const ParserConfig& config, const string_view libclangVersion )
        : _newestToolWriteTime{ 0 }
        , _argsHash{ makeArgsHash( options, libclangVersion ) }
    {
        vector<AbsolutePath> listToolFile;
        listToolFile.push_back( FileUtil::getExecutablePath() );
        listToolFile.push_back( options._builtinsPath );
        for ( const AbsolutePath& configFile : config._listLoadedFile )
        {
            listToolFile.push_back( configFile );
        }
        const bool bTemplateDir = options._emitTemplatesDir.empty() == false && FileUtil::isDirectory( options._emitTemplatesDir );
        const bool bListFailed  = bTemplateDir && FileUtil::collectFiles( options._emitTemplatesDir, sw::config::kExtReflectionTemplate, listToolFile, false ) == false;

        for ( const AbsolutePath& toolFile : listToolFile )
        {
            const uint64 writeTime = GeneratedFileUtil::getWriteTime( toolFile );
            if ( writeTime > _newestToolWriteTime )
                _newestToolWriteTime = writeTime;
        }
        // 템플릿 목록을 다 읽지 못했으면 바뀐 템플릿을 놓칠 수 있다 — 모두 낡은 것으로 보고 다시 만든다(경로는 collectFiles 가 알린다).
        if ( bListFailed )
            _newestToolWriteTime = MathUtil::kMaxUInt64;
    }

    bool IncrementalCheck::isUpToDate( const AbsolutePath& inputFile, const GeneratedPaths& paths, const GeneratedManifest* pManifest ) const
    {
        const uint64 manifestTime     = pManifest != nullptr ? GeneratedFileUtil::getWriteTime( paths._manifestPath ) : 0;
        const bool   bManifestMissing = manifestTime == 0 || FileUtil::exists( paths._cppPath ) == false ||
                                      ( paths.isInline() == false && ( FileUtil::exists( paths._headerPath ) == false || FileUtil::exists( paths._editorMetadataPath ) == false ) );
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
        // include 한 헤더도 같아야 한다. 없어졌으면(시각 0) 다시 만든다.
        for ( const ManifestDependency& dependency : record._listDependency )
        {
            auto cacheIt = _mapDependencyWriteTime.find( dependency._path.str() );
            if ( cacheIt == _mapDependencyWriteTime.end() )
                cacheIt = _mapDependencyWriteTime.emplace( dependency._path.str(), GeneratedFileUtil::getWriteTime( dependency._path ) ).first;
            if ( dependency._writeTime == 0 || cacheIt->second != dependency._writeTime )
                return false;
        }
        return true;
    }
} // namespace sw
