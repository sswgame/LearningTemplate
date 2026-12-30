#include "pch.h"

#include "Programs/ReflectionParser/Run/ReflectionPipeline.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/StringBuilder.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"
#include "Programs/ReflectionParser/Emit/CodeGenerator.h"
#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"
#include "Programs/ReflectionParser/Emit/LayoutSchemaGenerator.h"
#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"
#include "Programs/ReflectionParser/Parse/AstVisitor.h"
#include "Programs/ReflectionParser/Parse/CursorReader.h"
#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

#include "sw/config/ConfigConstants.h"

#include <clang-c/Index.h>

namespace sw
{
    /**
     * @brief 입력 하나(겹치지 않게 한 번씩)의 산출물 경로와 스탬프입니다. 스탬프는 실행마다 입력당 한 번만 읽는다.
     * @details 증분 판정 · 이름 충돌 검사 · 산출물 목록(FlagOps 우산 · 형식 · 경로 칸 · 스키마 결합형 · depfile)이 이 기록을 함께 쓴다.
     *          이번 실행에서 새로 쓴 입력은 디스크에 저장한 값과 같은 스탬프로 갱신한다.
     */
    struct ReflectionPipeline::InputRecord
    {
        const AbsolutePath*         _pInputFile;
        GeneratedPaths              _paths;
        optional<GeneratedManifest> _manifest; ///< 디스크에 읽을 수 있는 스탬프(없으면 자리 표시자이거나 이번 실행에 실패했다)
    };

    /** @brief 파싱해야 하는 입력 하나입니다. 키워드를 거를 때 읽은 내용을 파서에 그대로 넘깁니다(이중 I/O 방지). */
    struct ReflectionPipeline::PendingInput
    {
        InputRecord* _pRecord; ///< 이 입력의 기록. 산출물을 쓰면 스탬프를 바꾼다(입력마다 한 워커만 쓴다)
        string       _content;
        uint64       _inputWriteTime; /**< 내용을 읽기 전에 측정한 입력의 쓰기 시각 — 스탬프에 적는다(`GeneratedManifest::write`) */
    };

    /**
     * @brief 이번 실행의 번역 단위들이 함께 읽는 PCH 입니다. 원본은 `ReflectionParser.pch.h`(`pch.h` 하나를 include)다.
     * @details 언리얼 UBT 가 모듈의 공유 PCH 를 쓰는 자리다. 스스로 구운 것은 실행 끝에 지운다(다음 실행의 인자 · 헤더와 맞는다는 보장이 없다).
     *          `--shared-pch` 로 받은 것은 빌드 체계가 최신으로 지키는 다른 단계의 산출물이라 그대로 둔다.
     */
    struct ReflectionPipeline::ModulePCH
    {
        AbsolutePath          _pchPath;
        uint64                _dependencyListHash{ 0 }; ///< PCH 의 공유 의존 목록. PCH 를 읽은 번역 단위의 스탬프가 모두 이것을 가리킨다. 스스로 구웠으면 그때 include 한 프로젝트 헤더, 받은 것이면 PCH 파일 하나다
        unordered_set<string> _uniqueDependencyPath;    ///< 위 목록의 경로

        /**
         * @brief 이 PCH 를 읽은 번역 단위의 의존에서 PCH 목록에 든 것을 빼고, 대신 그 목록의 해시를 더합니다.
         * @details PCH 안의 헤더가 번역 단위의 include 목록에 나오는지는 libclang 판에 달렸다. 나오지 않아도 목록은 늘 가리킨다.
         */
        void shareDependencies( vector<ManifestDependency>& inoutListDependency, vector<uint64>& outListSharedDependency ) const
        {
            VectorUtil::removeIf( inoutListDependency, [this]( const ManifestDependency& dependency )
            { return _uniqueDependencyPath.count( dependency._path.str() ) != 0; } );
            outListSharedDependency.push_back( _dependencyListHash );
        }
    };

    /** @brief 이번 실행의 파싱 워커와 실패한 입력 수입니다. 태스크가 이것과 입력 · PCH 를 가리키므로 기다린 뒤에 놓습니다. */
    struct ReflectionPipeline::ParseQueue
    {
        TaskSubsystem _tasks;
        atomic<int32> _errorCount{ 0 };
    };

    namespace
    {
        /** @brief 디스크 대신 넘길 파일 내용입니다. 이미 읽은 헤더, 또는 디스크에 없는 묶음 TU 원본에 씁니다. */
        struct ParserUnsavedFile
        {
            const string* _pPath;
            const string* _pContent;
        };

        /** @class ParserContext @brief libclang CXIndex / CXTranslationUnit 수명을 쥡니다. clang 인자는 `ParserConfig` 가 만듭니다. */
        class ParserContext
        {
        public:
            /** @param bExcludePCHDeclarations 참이면 번역 단위의 자식에서 PCH 안의 선언을 뺀다(방문이 엔진 헤더 선언을 PCH 에서 모두 되살리지 않는다). 대상이 PCH 안에 없을 때만 켠다 */
            ParserContext( const ParserConfig& config, const bool bExcludePCHDeclarations )
                : _pConfig{ &config }
                , _index{ clang_createIndex( bExcludePCHDeclarations ? 1 : 0, 0 ) }
                , _translationUnit{ nullptr }
            {
            }

            ~ParserContext()
            {
                if ( _translationUnit != nullptr )
                {
                    clang_disposeTranslationUnit( _translationUnit );
                    _translationUnit = nullptr;
                }
                if ( _index != nullptr )
                {
                    clang_disposeIndex( _index );
                    _index = nullptr;
                }
            }

            ParserContext( const ParserContext& )            = delete;
            ParserContext& operator=( const ParserContext& ) = delete;

            /**
             * @brief 파일 하나를 파싱해 AST(CXTranslationUnit)를 만듭니다.
             * @param filePath 파싱할 주 파일 경로
             * @param listIncludePath 추가 include 경로 목록
             * @param listUnsaved 디스크 대신 넘길 내용(키워드 스캔과 이중 I/O 방지 · 디스크에 없는 주 파일)
             * @param bReportErrors 거짓이면 clang 오류를 오류 로그 대신 추적 로그로 남깁니다(실패하면 다시 해 볼 시도용)
             * @param listExtraArgument 설정의 인자 뒤에 붙일 인자(PCH 굽기의 `-x c++-header`, 읽기의 `-include-pch <파일>`)
             * @param extraFlags 더 붙일 libclang 파싱 깃발(PCH 굽기의 `CXTranslationUnit_ForSerialization`)
             * @return 파싱 성공 여부(clang 오류가 하나라도 있으면 실패)
             */
            [[nodiscard]] bool parse( const string& filePath, const vector<string>& listIncludePath, const vector<ParserUnsavedFile>& listUnsaved, const bool bReportErrors = true,
                                      const vector<string>& listExtraArgument = {}, const uint32 extraFlags = 0 )
            {
                if ( _index == nullptr )
                {
                    SW_LOG_ERROR_ID( "ParserContext.FailedCreateCXIndex", "Failed to create CXIndex." );
                    return false;
                }

                if ( _translationUnit != nullptr )
                {
                    clang_disposeTranslationUnit( _translationUnit );
                    _translationUnit = nullptr;
                }

                vector<string> listArgumentString = _pConfig->makeArgs( listIncludePath );
                listArgumentString.insert( listArgumentString.end(), listExtraArgument.begin(), listExtraArgument.end() );
                vector<const utf8*> listArgumentPointer;
                listArgumentPointer.reserve( listArgumentString.size() );
                for ( const string& argument : listArgumentString )
                {
                    listArgumentPointer.push_back( argument.c_str() );
                }

                vector<CXUnsavedFile> listCxUnsaved;
                listCxUnsaved.reserve( listUnsaved.size() );
                for ( const ParserUnsavedFile& unsaved : listUnsaved )
                {
                    CXUnsavedFile cxUnsaved{};
                    cxUnsaved.Filename = unsaved._pPath->c_str();
                    cxUnsaved.Contents = unsaved._pContent->c_str();
                    cxUnsaved.Length   = static_cast<uint32>( unsaved._pContent->size() );
                    listCxUnsaved.push_back( cxUnsaved );
                }

                // DetailedPreprocessingRecord 는 annotate 매크로 경로에 필요 없고 TU 비용만 크다
                constexpr uint32 kParseFlags = CXTranslationUnit_SkipFunctionBodies | CXTranslationUnit_Incomplete;
                _translationUnit             = clang_parseTranslationUnit(
                    _index, filePath.c_str(), listArgumentPointer.data(), static_cast<int32>( listArgumentPointer.size() ),
                    listCxUnsaved.empty() ? nullptr : listCxUnsaved.data(), static_cast<uint32>( listCxUnsaved.size() ), kParseFlags | extraFlags );

                if ( _translationUnit == nullptr )
                {
                    SW_LOG_ERROR_ID( "ParserContext.ClangParseTranslationUnitFailed", "clang_parseTranslationUnit failed for: %#", filePath );
                    return false;
                }

                bool         bHasError       = false;
                const uint32 diagnosticCount = clang_getNumDiagnostics( _translationUnit );
                for ( uint32 diagnosticIndex = 0; diagnosticIndex < diagnosticCount; ++diagnosticIndex )
                {
                    const CXDiagnostic diagnostic = clang_getDiagnostic( _translationUnit, diagnosticIndex );
                    if ( clang_getDiagnosticSeverity( diagnostic ) >= CXDiagnostic_Error )
                    {
                        const CXString message = clang_formatDiagnostic( diagnostic, clang_defaultDiagnosticDisplayOptions() );
                        if ( bReportErrors )
                            SW_LOG_ERROR_ID( "ParserContext.ClangError", "%#", clang_getCString( message ) );
                        else
                            SW_LOG_TRACE_ID( "ParserContext.ClangNote", "%#", clang_getCString( message ) );
                        clang_disposeString( message );
                        bHasError = true;
                    }
                    clang_disposeDiagnostic( diagnostic );
                }

                if ( bHasError && bReportErrors )
                    SW_LOG_ERROR_ID( "ParserContext.ParsingFailedErrorsCheck", "Parsing failed with errors. Check include paths with --include." );
                return bHasError == false;
            }

            /** @brief 파싱한 번역 단위를 PCH 파일로 씁니다. `CXTranslationUnit_ForSerialization` 으로 파싱한 것이어야 합니다. */
            [[nodiscard]] bool save( const string& path ) const
            {
                if ( _translationUnit == nullptr )
                    return false;
                return clang_saveTranslationUnit( _translationUnit, path.c_str(), clang_defaultSaveOptions( _translationUnit ) ) == CXSaveError_None;
            }

            /** @brief 생성된 clang TranslationUnit을 반환합니다. */
            CXTranslationUnit getTranslationUnit() const { return _translationUnit; }

        private:
            const ParserConfig* _pConfig;
            CXIndex             _index;
            CXTranslationUnit   _translationUnit;
        };

        struct ReflectionPipelineInternal
        {
            /** @brief @p manifestPath 의 스탬프입니다. 없거나 읽을 수 없으면 비었습니다. */
            static optional<GeneratedManifest> readManifest( const AbsolutePath& manifestPath )
            {
                GeneratedManifest manifest;
                if ( GeneratedManifest::read( manifestPath, manifest ) == false )
                    return nullopt;
                return manifest;
            }

            /**
             * @brief 입력마다 스탬프의 @p pMember 줄을 @p outListLine 뒤에 모읍니다(입력 차례). 스탬프가 없는 입력이 있으면 @p pListName 을 쓰지 않는다고 알리고 false 입니다.
             * @details 입력마다 스탬프가 있다(애노테이션이 없는 헤더도 빈 산출물과 스탬프를 쓴다). 없는 입력은 이번 실행에 실패한 것이고, 그 줄이 목록에서 조용히 빠지면
             *          목록을 읽는 검사가 빠진 타입 · 칸을 "없다" 로 본다(콘텐츠 모듈 검사 · 끊어진 경로 검사).
             */
            template <typename TRecord>
            [[nodiscard]] static bool collectManifestLines( const vector<TRecord>& listInput, vector<string> GeneratedManifest::* pMember, const utf8* pListName,
                                                            vector<string>& outListLine )
            {
                for ( const TRecord& record : listInput )
                {
                    if ( record._manifest.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "ReflectionPipeline.ListMissingStamp", "%# is not written - '%#' has no stamp (it failed above)", pListName, record._paths._manifestPath.str() );
                        return false;
                    }
                    const vector<string>& listLine = ( *record._manifest ).*pMember;
                    outListLine.insert( outListLine.end(), listLine.begin(), listLine.end() );
                }
                return true;
            }

            /** @brief 스탬프의 `type` 줄(`정규 이름\t등록 이름`)입니다. 등록 이름은 런타임 레지스트리가 짧은 이름으로 올리는 값이다(클래스 안 열거는 `바깥::Type`). */
            static string makeTypeLine( const string& fullyQualifiedName, const string& registeredName )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "%#\t%#", fullyQualifiedName, registeredName );
                return textBuilder.toString();
            }

            /**
             * @brief 한 모듈의 타입 · 열거형(`정규 이름\t등록 이름` 줄)에서 등록 이름이 겹치면 둘을 적고 false 입니다.
             * @details 레지스트리는 짧은 이름으로도 찾는다(씬 · 프리팹 · `addComponentByName`). 같은 모듈에서 겹치면 등록 순서에 따라 다른 타입이 선택될 수 있어 생성 단계에서 막는다.
             *          이름 비교는 `hashed_string` 처럼 대소문자를 무시한다.
             *          모듈 사이의 겹침(게임이 엔진 이름을 다시 쓰는 것)은 올리는 순서의 문제라 런타임 경고(`TypeRegistry::registerClass`)에 남긴다.
             */
            static bool validateShortNameCollision( const vector<string>& listLine, const string& moduleName )
            {
                unordered_map<string, string> mapNameToFullyQualifiedName;
                bool                          bUnique = true;
                for ( const string& line : listLine )
                {
                    const size_t      tab                = line.find( '\t' );
                    const string_view fullyQualifiedName = string_view( line ).substr( 0, tab );
                    const string_view name               = string_view( line ).substr( tab + 1 );
                    const auto [iter, bInserted]         = mapNameToFullyQualifiedName.emplace( StringUtil::toLower( name ), string( fullyQualifiedName ) );
                    if ( bInserted || iter->second == fullyQualifiedName )
                        continue;
                    SW_LOG_ERROR_ID( "ReflectionPipeline.ShortNameCollision",
                                     "Reflected types '%#' and '%#' in module '%#' share the short name '%#' - lookups by short name (scenes, prefabs, addComponentByName) would pick one silently. Rename one.",
                                     iter->second, fullyQualifiedName, moduleName, name );
                    bUnique = false;
                }
                return bUnique;
            }

            /** @brief `clang_getInclusions` 가 넘기는 것을 모으는 자리입니다. */
            struct InclusionCollector
            {
                CXTranslationUnit           _translationUnit;
                string                      _outputDirPrefix;     ///< 슬래시 · 끝에 `/` — 이 아래는 이 단계 자신의 산출물이라 의존이 아니다
                string                      _outputDirRealPrefix; ///< 같은 폴더의 실제 경로(8.3 짧은 이름 · 심볼릭 링크를 푼 것). include 경로는 실제 경로로 온다
                uint64                      _runStartTime;
                const IncrementalCheck*     _pWriteTimeCache; ///< 경로마다 stat 한 번 — 병렬 번역 단위들이 같은 헤더를 함께 본다
                vector<ManifestDependency>* _pListDependency;
                unordered_set<string>       _uniqueSeenPath;    ///< `_pListDependency` 에 넣은 경로. include 발생마다 목록을 훑지 않게
                unordered_map<string, bool> _mapFolderToSystem; ///< 폴더마다 시스템 헤더인지. 답은 헤더를 찾은 include 자리가 정해 한 폴더의 파일은 같고, 파일마다 묻는 `clang_getLocationForOffset` 은 느리다
            };

            /** @brief include 된 파일 하나를 의존으로 적습니다 — 시스템 헤더 · 출력 폴더 · 디스크에 없는 파일(묶음 TU 의 가상 원본)은 뺍니다. */
            static void collectInclusion( CXFile includedFile, CXSourceLocation*, uint32, CXClientData clientData )
            {
                InclusionCollector& collector = *static_cast<InclusionCollector*>( clientData );
                const string        fileName  = CursorReader::takeString( clang_getFileName( includedFile ) );
                const auto [iter, bInserted]  = collector._mapFolderToSystem.emplace( string( PathUtil::getFolderPart( fileName ) ), false );
                if ( bInserted )
                    iter->second = clang_Location_isInSystemHeader( clang_getLocationForOffset( collector._translationUnit, includedFile, 0 ) ) != 0;
                if ( iter->second )
                    return;
                CXString               realName = clang_File_tryGetRealPathName( includedFile );
                optional<AbsolutePath> path     = clang_getCString( realName ) != nullptr ? AbsolutePath::tryMake( clang_getCString( realName ) ) : nullopt;
                clang_disposeString( realName );
                if ( path.has_value() == false )
                    path = AbsolutePath::tryMake( fileName );
                const bool bSkipPath = path.has_value() == false || PathUtil::isPathUnderRoot( collector._outputDirPrefix, path->str(), RootInclusion::ExcludeRoot ) ||
                                       ( collector._outputDirRealPrefix.empty() == false && PathUtil::isPathUnderRoot( collector._outputDirRealPrefix, path->str(), RootInclusion::ExcludeRoot ) );
                if ( bSkipPath )
                    return;
                const uint64 writeTime = collector._pWriteTimeCache->getDependencyWriteTime( *path );
                if ( writeTime == 0 || collector._uniqueSeenPath.insert( path->str() ).second == false )
                    return;
                // 이번 실행이 시작된 뒤에 바뀐 것은 0 으로 — 파싱하는 동안 저장한 편집을 다음 실행이 놓치지 않게(`markRunStart`).
                collector._pListDependency->push_back( ManifestDependency{ std::move( *path ), writeTime >= collector._runStartTime ? 0 : writeTime } );
            }

            /** @brief 번역 단위가 include 한 프로젝트 헤더들을 모읍니다(입력 자신도 들어간다 — 해가 없다). */
            static vector<ManifestDependency> collectDependencies( CXTranslationUnit translationUnit, const AbsolutePath& outputDir, uint64 runStartTime, const IncrementalCheck& writeTimeCache )
            {
                vector<ManifestDependency> listDependency;
                // 출력 폴더는 받은 꼴과 실제 경로 둘로 거른다 — clang 은 include 한 파일을 실제 경로로 주는데, 받은 경로는 8.3 짧은 이름
                // (`RUNNER~1`)이거나 링크일 수 있다(Windows CI 의 TEMP 가 그렇다).
                const AbsolutePath realOutputDir = FileUtil::makeCanonicalPath( outputDir ).value_or( AbsolutePath{} );
                InclusionCollector collector{ translationUnit, outputDir.str(), realOutputDir.str(), runStartTime, &writeTimeCache, &listDependency, {}, {} };
                for ( string* pPrefix : { &collector._outputDirPrefix, &collector._outputDirRealPrefix } )
                {
                    if ( pPrefix->empty() == false && pPrefix->back() != '/' )
                        pPrefix->push_back( '/' );
                }
                clang_getInclusions( translationUnit, &collectInclusion, &collector );
                return listDependency;
            }

            /** @brief `includesFile` 이 찾는 파일과 그 답입니다. */
            struct InclusionSearch
            {
                CXFile _target;
                uint8  _bFound : 1;
            };

            static void findInclusion( CXFile includedFile, CXSourceLocation*, uint32, CXClientData clientData )
            {
                InclusionSearch& search = *static_cast<InclusionSearch*>( clientData );
                if ( clang_File_isEqual( includedFile, search._target ) != 0 )
                    search._bFound = SW_TRUE;
            }

            /** @brief 번역 단위가 @p path 를 include 해 읽었으면 true 입니다. 파일 동일성으로 비교한다(경로 철자 · 슬래시가 달라도 같다). */
            static bool includesFile( CXTranslationUnit translationUnit, const AbsolutePath& path )
            {
                InclusionSearch search{ clang_getFile( translationUnit, path.str().c_str() ), SW_FALSE };
                if ( search._target == nullptr )
                    return false;
                clang_getInclusions( translationUnit, &findInclusion, &search );
                return search._bFound == SW_TRUE;
            }

            /** @brief Makefile depfile 의 경로 한 조각 — 슬래시로, 공백 · `#` · `$` 를 이스케이프합니다. */
            static string escapeDepfilePath( string_view path )
            {
                string escaped;
                escaped.reserve( path.size() + 8 );
                for ( const utf8 character : path )
                {
                    if ( character == ' ' || character == '#' )
                        escaped.push_back( '\\' );
                    if ( character == '$' )
                        escaped.push_back( '$' );
                    escaped.push_back( character == '\\' ? '/' : character );
                }
                return escaped;
            }

            /** @brief 묶음 TU 의 주 파일 이름입니다. 디스크에는 없고 내용으로만 넘깁니다. */
            static constexpr const utf8* kBatchSourceName = "ReflectionParser.batch.cpp";

            /** @brief 모듈 PCH 의 원본 헤더 · PCH 파일 이름(출력 폴더 안)입니다. 원본은 `pch.h` 하나를 include 한다. */
            static constexpr const utf8* kModulePCHHeaderName = "ReflectionParser.pch.h";
            static constexpr const utf8* kModulePCHName       = "ReflectionParser.pch";

            /** @brief PCH 를 읽는 인자입니다. PCH 가 없으면 비어 있다. */
            static vector<string> makePCHArgs( const AbsolutePath* pPCHPath )
            {
                if ( pPCHPath == nullptr )
                    return {};
                return vector<string>{ "-include-pch", pPCHPath->str() };
            }

            /**
             * @brief 소스 텍스트에 리플렉션 매크로 철자(`annotation::kArrLeadingMacroName`)가 있는지 봅니다.
             * @details 없으면 무거운 libclang 파싱을 통째로 건너뛰고 빈 산출물을 씁니다.
             */
            static bool hasReflectionKeywords( const string_view source )
            {
                for ( const utf8* pKeyword : annotation::kArrLeadingMacroName )
                {
                    if ( source.find( pKeyword ) != string_view::npos )
                        return true;
                }
                return false;
            }

            /** @brief `타입 이름 = 기본값` 꼴로 인자 목록을 씁니다. */
            static void appendParameterList( StringBuilder<constant::buffer::kMax8192>& outValue, const vector<ParsedParameterInfo>& listParameter )
            {
                for ( size_t paramIndex = 0; paramIndex < listParameter.size(); ++paramIndex )
                {
                    const ParsedParameterInfo& parameter = listParameter[paramIndex];
                    outValue.appendFormat( "%#%#", paramIndex == 0 ? "" : ", ", parameter._typeName );
                    if ( parameter._name.empty() == false )
                        outValue.appendFormat( " %#", parameter._name );
                    if ( parameter._defaultValue.empty() == false )
                        outValue.appendFormat( " = %#", parameter._defaultValue );
                }
            }

            /** @brief 켜진 애노테이션 플래그를 `  [이름]` 으로 씁니다. 이름은 필드 표(`PredefinedAnnotationField.xxx`)를 코드젠과 같이 돈다. 손 목록이면 새 키가 덤프에서 빠진다. */
            template <typename TParsed>
            static void appendAnnotationFlags( StringBuilder<constant::buffer::kMax8192>& outValue, const TParsed& parsed )
            {
                for ( const AnnotationOutput& output : { AnnotationOutput::collectRuntime( parsed ), AnnotationOutput::collectEditor( parsed ) } )
                {
                    for ( const string& flag : output._listFlag )
                    {
                        outValue.appendFormat( "  [%#]", flag );
                    }
                }
            }

            /**
             * @brief `--dump` — @p header 에서 뽑은 것을 사람이 읽는 꼴로 표준 출력에 한 번에 씁니다.
             * @details "왜 이 프로퍼티가 인스펙터에 없나 · 왜 이 컴포넌트를 씬이 못 찾나" 를 묻는 자리다(파서가 무엇을 봤는지 보여 준다).
             *          타입(부모 · 팩토리 · 추상), 프로퍼티(타입 · 값 자리 · 컨테이너 · 범위 · 플래그), 함수, enum 값까지 적는다.
             *          헤더 여럿을 동시에 쓸 수 있어 한 덩어리로 내보낸다. 스키마 줄을 Emit 의 `LayoutSchemaGenerator` 에서 받아 파싱 결과(`ParsedHeader`)의 멤버로 두지 않는다(Parse 가 Emit 을 보지 않는다).
             */
            static void printDump( const ParsedHeader& header, const string& inputFile, const LayoutSchemaGenerator& layoutSchema )
            {
                StringBuilder<constant::buffer::kMax8192> out;
                out.appendFormat( "== %#\n", inputFile );
                for ( size_t typeIndex = 0; typeIndex < header._listType.size(); ++typeIndex )
                {
                    const ParsedTypeInfo& type = header._listType[typeIndex];
                    out.appendFormat( "REFLECT %#", type._fullyQualifiedName );
                    if ( type._parentFullyQualifiedName.empty() == false )
                        out.appendFormat( " : %#", type._parentFullyQualifiedName );
                    if ( type._bComponentFactory == SW_TRUE )
                        out.append( "  [component factory]" );
                    if ( type._bAbstract == SW_TRUE )
                        out.append( "  [abstract]" );
                    if ( type._bStatic == SW_TRUE )
                        out.append( "  [static]" );
                    if ( type._readValidate.empty() == false )
                        out.appendFormat( "  ReadValidate=%#", type._readValidate );
                    out.append( "\n" );
                    for ( const ParsedPropertyInfo& prop : type._listProperty )
                    {
                        out.appendFormat( "  PROPERTY %# : %#", prop._name, prop._typeName );
                        if ( prop._bIsBitField == SW_TRUE )
                            out.append( "  [bit field - located at runtime]" );
                        else if ( prop._bIsAccessor == SW_TRUE )
                            out.appendFormat( "  [accessor %#()]", prop._memberName );
                        const ParsedPropertyInfo::ContainerNode& container = prop._container;
                        if ( container._bIsContainer == SW_TRUE )
                        {
                            out.appendFormat( "  [container %#", container._containerType );
                            if ( container._keyTypeName.empty() == false )
                                out.appendFormat( " key=%#", container._keyTypeName );
                            if ( container._elementTypeName.empty() == false )
                                out.appendFormat( " element=%#", container._elementTypeName );
                            out.append( "]" );
                        }
                        if ( prop._bHasMinRange == SW_TRUE )
                            out.appendFormat( "  Min=%#", prop._minRange );
                        if ( prop._bHasMaxRange == SW_TRUE )
                            out.appendFormat( "  Max=%#", prop._maxRange );
                        if ( prop._bHasMaxCount == SW_TRUE )
                            out.appendFormat( "  MaxCount=%#", prop._maxCount );
                        if ( prop._bAssetPath == SW_TRUE )
                            out.appendFormat( "  [asset %#]", prop._assetType.empty() ? "any" : prop._assetType.c_str() );
                        appendAnnotationFlags( out, prop );
                        if ( prop._bHasUIMinRange == SW_TRUE )
                            out.appendFormat( "  UIMin=%#", prop._uiMinRange );
                        if ( prop._bHasUIMaxRange == SW_TRUE )
                            out.appendFormat( "  UIMax=%#", prop._uiMaxRange );
                        if ( prop._units.empty() == false )
                            out.appendFormat( "  Units=%#", prop._units );
                        if ( prop._editCondition.empty() == false )
                            out.appendFormat( "  EditCondition=\"%#\"", prop._editCondition );
                        if ( prop._visibleCondition.empty() == false )
                            out.appendFormat( "  VisibleCondition=\"%#\"", prop._visibleCondition );
                        if ( prop._inspector.empty() == false )
                            out.appendFormat( "  Inspector=%#", prop._inspector );
                        if ( prop._fileFilter.empty() == false )
                            out.appendFormat( "  FileFilter=\"%#\"", prop._fileFilter );
                        if ( prop._watch.empty() == false )
                            out.appendFormat( "  [Watch=%#]", prop._watch );
                        if ( prop._repNotify.empty() == false )
                            out.appendFormat( "  RepNotify=%#%#", prop._repNotify, prop._bRepNotifyTakesOldValue == SW_TRUE ? "(old)" : "()" );
                        for ( const string& alias : prop._listAlias )
                        {
                            out.appendFormat( "  alias=%#", alias );
                        }
                        out.append( "\n" );
                    }
                    for ( const ParsedFunctionInfo& method : type._listMethod )
                    {
                        out.appendFormat( "  FUNCTION %#(", method._name );
                        appendParameterList( out, method._listParameter );
                        out.appendFormat( ") -> %#", method._returnTypeName.empty() ? "void" : method._returnTypeName.c_str() );
                        if ( method._bStatic == SW_TRUE )
                            out.append( "  [static]" );
                        appendAnnotationFlags( out, method );
                        if ( method._editorPreview.empty() == false )
                            out.appendFormat( "  [EditorPreview=%#]", method._editorPreview );
                        if ( method._devCommand.has_value() )
                            out.appendFormat( "  [DevCommand=%#]", *method._devCommand );
                        if ( method._watch.empty() == false )
                            out.appendFormat( "  [Watch=%#]", method._watch );
                        if ( method._wallWatch.empty() == false )
                            out.appendFormat( "  [WallWatch=%#]", method._wallWatch );
                        if ( method._bConstructor == SW_TRUE )
                            out.append( "  [constructor]" );
                        out.append( "\n" );
                    }
                    for ( const ParsedTypeInfo::EventInfo& event : type._listEvent )
                    {
                        out.appendFormat( "  EVENT %#(", event._annotation._name );
                        appendParameterList( out, event._listParameter );
                        out.append( ")\n" );
                    }
                    out.appendFormat( "%#\n", layoutSchema.makeDumpLine( typeIndex ) );
                }
                for ( const ParsedEnumInfo& enumInfo : header._listEnum )
                {
                    out.appendFormat( "ENUM %# : %#%#\n", enumInfo._fullyQualifiedName, enumInfo._underlyingType,
                                      enumInfo._bIsBitFlag == SW_TRUE ? "  [Flags]" : "" );
                    for ( const ParsedEnumeratorInfo& enumerator : enumInfo._listEnumerator )
                    {
                        out.appendFormat( "  %# = %#\n", enumerator._name, enumerator._value );
                    }
                }
                (void)Process::writeStandardOutput( out.view() ); // 진단용 덤프 — 산출물이 아니다
            }
        };
    } // namespace

    ReflectionPipeline::ReflectionPipeline( const ParserParams& params, const ParserSession& session )
        : _pParams{ &params }
        , _pSession{ &session }
        , _sharedDependency{ params._intermediateDir }
        , _incrementalCheck{ params, session._config, CursorReader::takeString( clang_getClangVersion() ), _sharedDependency }
        , _runStartTime{ 0 }
        , _listIncludePath{}
        , _phaseMutex{}
        , _phaseTimings{}
    {
        // 출력 디렉터리를 include 경로 맨 앞에 한 번만 넣는다(원본이 다른 생성 헤더를 include 할 수 있다).
        _listIncludePath.reserve( params._listIncludePath.size() + 1 );
        _listIncludePath.push_back( params._outputDir.str() );
        for ( const string& includePath : params._listIncludePath )
        {
            _listIncludePath.push_back( includePath );
        }
    }

    int32 ReflectionPipeline::run( const Duration setupSeconds )
    {
        Stopwatch runTimer;
        Stopwatch phaseTimer;
        addPhaseTime( parsephase::kSetup, setupSeconds );
        int32  errorCount = 0;
        uint32 upToDate   = 0;
        uint32 noReflect  = 0;

        // 이번 실행의 시작을 먼저 적는다 — 이 뒤에 바뀐 의존은 0 으로 적혀 다음 실행이 다시 본다(`GeneratedFileUtil::markRunStart`).
        _runStartTime = GeneratedFileUtil::markRunStart( _pParams->_intermediateDir );

        // 기록은 입력 수만큼 먼저 잡는다. 파싱 대기 입력이 기록을 가리키므로 자라며 옮겨지면 안 된다.
        vector<InputRecord> listInput;
        listInput.reserve( _pParams->_listInputFile.size() );
        vector<PendingInput>  listPending;       // 헤더 입력(한 TU 로 묶는다)
        vector<PendingInput>  listPendingSource; // .cpp 입력(하나씩 파싱한다)
        unordered_set<string> uniqueVisitedInput;
        for ( const AbsolutePath& inputFile : _pParams->_listInputFile )
        {
            // 같은 헤더가 두 번 오면 한 번만 처리한다. 묶음 TU 에서는 둘째 대상이 선언을 하나도 못 받아 빈 산출물로 첫째를 덮는다.
            if ( uniqueVisitedInput.insert( inputFile.str() ).second == false )
                continue;

            const GeneratedPaths newPaths = GeneratedPaths::make( _pParams->_outputDir, _pParams->_intermediateDir, inputFile );
            listInput.push_back( InputRecord{ &inputFile, newPaths, ReflectionPipelineInternal::readManifest( newPaths._manifestPath ) } );
            InputRecord&          record = listInput.back();
            const GeneratedPaths& paths  = record._paths;
            // `--dump` 는 무엇을 뽑았는지 보려는 실행이라 최신이어도 다시 파싱한다.
            if ( _pParams->_bDump == false && _incrementalCheck.isUpToDate( inputFile, paths, record._manifest.findValue() ) )
            {
                SW_LOG_TRACE_ID( "ReflectionPipeline.UpDateSkippingAST", "Up-to-date, skipping AST parsing: %#", inputFile.str() );
                ++upToDate;
                continue;
            }

            // 시각을 읽기 전에 측정한다. 읽은 뒤에 저장한 편집은 이 값과 달라 다음 실행이 다시 파싱한다(`GeneratedManifest::write` 설명).
            const uint64 inputWriteTime = GeneratedFileUtil::getWriteTime( inputFile );
            string       content;
            if ( FileUtil::readTextFile( inputFile, content ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "ReflectionPipeline.FailedReadInput", "Failed to read input: %#", inputFile.str() );
                ++errorCount;
                continue;
            }

            // 리플렉션 매크로가 지워진 뒤에도 이전 등록자가 남아 계속 컴파일되지 않도록 빈 산출물을 쓴다.
            if ( ReflectionPipelineInternal::hasReflectionKeywords( content ) == false )
            {
                SW_LOG_TRACE_ID( "ReflectionPipeline.NoReflectionAnnotationsFound", "No reflection annotations found, emitting empty output: %#", inputFile.str() );
                ++noReflect;
                if ( writeOutputs( record, ParsedHeader{}, inputWriteTime, {}, {} ) == false )
                    ++errorCount;
                continue;
            }

            // .cpp 는 끝에서 자기 산출물(inl)을 include 한다. 파서가 그 .cpp 를 읽을 때 파일이 있어야 한다(CMake 도 구성 때 자리 표시자를 심는다).
            // 자리 표시자에는 스탬프가 없어 최신으로 보이지 않는다.
            const bool bPlaceholderMissing = paths.isInline() && FileUtil::exists( paths._cppPath ) == false;
            if ( bPlaceholderMissing && GeneratedFileUtil::writeIfChanged( paths._cppPath, "// AUTO-GENERATED placeholder - regenerated by ReflectionParser\n" ) == false )
            {
                ++errorCount;
                continue;
            }

            vector<PendingInput>& listTarget = paths.isInline() ? listPendingSource : listPending;
            listTarget.push_back( PendingInput{ &record, std::move( content ), inputWriteTime } );
        }

        addPhaseTime( parsephase::kCheck, phaseTimer.lap() );
        SW_LOG_INFO_ID( "ReflectionPipeline.ParsingInputUpDate", "Parsing %# of %# input(s) (%# up to date, %# without annotations).", listPending.size() + listPendingSource.size(),
                        _pParams->_listInputFile.size(), upToDate, noReflect );
        errorCount += parseInputs( listPending, listPendingSource );
        static_cast<void>( phaseTimer.lap().toSeconds() ); // PCH · 파싱 · 방문 · 쓰기는 그 자리에서 더했다

        if ( writeFlagOpsUmbrella( listInput ) == false )
            ++errorCount;
        if ( writeReflectedTypesList( listInput ) == false )
            ++errorCount;
        if ( writeAssetFieldList( listInput ) == false )
            ++errorCount;
        if ( writeLayoutSchemaList( listInput ) == false )
            ++errorCount;
        if ( writeDepfile( listInput ) == false )
            ++errorCount;
        removeUnreferencedDependencyLists( listInput );
        addPhaseTime( parsephase::kLists, phaseTimer.lap() );
        logPhaseTimes( listPending.size() + listPendingSource.size(), setupSeconds.toSeconds() + runTimer.getElapsed().toSeconds() );
        return errorCount;
    }

    int32 ReflectionPipeline::bakeSharedPCH( const Duration setupSeconds )
    {
        Stopwatch runTimer;
        addPhaseTime( parsephase::kSetup, setupSeconds );
        _runStartTime = GeneratedFileUtil::markRunStart( _pParams->_intermediateDir );

        AbsolutePath               pchPath;
        vector<ManifestDependency> listDependency;
        if ( bakePCH( pchPath, listDependency ) == false )
            return 1;
        addPhaseTime( parsephase::kPCH, runTimer.getElapsed() );

        vector<string> listDependencyPath;
        listDependencyPath.reserve( listDependency.size() );
        for ( const ManifestDependency& dependency : listDependency )
        {
            listDependencyPath.push_back( dependency._path.str() );
        }
        if ( writeDepfile( { pchPath.str() }, std::move( listDependencyPath ) ) == false )
            return 1;
        logPhaseTimes( 0, setupSeconds.toSeconds() + runTimer.getElapsed().toSeconds() );
        return 0;
    }

    /**
     * @details 파싱 비용의 거의 전부는 헤더 자신이 아니라 공통 include 다. 강제 include(`Core/CoreMinimal.h`) 하나만 파싱하는 데
     *          0.52 초, 엔진 공통 헤더(Windows · D3D)까지 가면 1.0 초인데, Engine 의 입력 27 개를 한 TU 로 묶어도 1.04 초였다
     *          (Release, 실측). 헤더마다 TU 를 따로 만들면 같은 것을 헤더 수만큼 다시 파싱하고, 워커 16 개가 한꺼번에 파싱하면
     *          메모리 대역을 다퉈 한 개가 1.0 → 2.1 초로 늘어난다.
     */
    void ReflectionPipeline::parseHeaders( const vector<PendingInput>& listPending, const ModulePCH* pPCH, ParseQueue& inoutQueue ) const
    {
        // PCH 를 읽을 때는 헤더 하나도 묶음으로 읽는다. 헤더를 주 파일로 읽으면 PCH 에 이미 든 같은 헤더와 정의가 겹친다(`#pragma once` 는 주 파일에 듣지 않는다).
        const bool bUseBatch = listPending.size() > 1 || pPCH != nullptr;
        if ( bUseBatch )
        {
            int32 errorCount = 0;
            bool  bParsed    = parseBatch( listPending, pPCH, errorCount );
            // 입력 헤더가 PCH 안에 있거나 PCH 와 맞지 않는다. 묶음은 PCH 없이도 읽힌다.
            if ( bParsed == false && pPCH != nullptr )
                bParsed = parseBatch( listPending, nullptr, errorCount );
            inoutQueue._errorCount.fetch_add( errorCount );
            if ( bParsed )
                return;
            // 묶음이 clang 오류로 실패했다. 어느 헤더가 깨졌는지 헤더마다 파싱해 그 헤더의 오류로 알리고, 나머지는 그대로 만든다(위의 까닭으로 PCH 없이).
            SW_LOG_WARNING_ID( "ReflectionPipeline.OneTranslationUnitInput", "One translation unit for %# input(s) did not parse; parsing them one by one.", listPending.size() );
        }
        submitEach( listPending, nullptr, inoutQueue );
    }

    int32 ReflectionPipeline::parseInputs( const vector<PendingInput>& listPendingHeader, const vector<PendingInput>& listPendingSource ) const
    {
        const size_t inputCount = listPendingHeader.size() + listPendingSource.size();
        if ( inputCount == 0 )
            return 0;

        // 다른 단계가 구운 PCH(`--shared-pch`)는 굽는 값이 없으니 헤더 묶음도 읽는다.
        const bool bSharedPCH = _pParams->_sharedPCHPath.empty() == false;
        Stopwatch  pchTimer;
        ModulePCH  pch;
        if ( bSharedPCH )
        {
            if ( openModulePCH( pch ) == false )
                return 1; // 까닭은 openModulePCH 가 남겼다. PCH 없이 다시 하지 않는다 — 굽는 단계와의 의존이 빠진 것이다
            addPhaseTime( parsephase::kPCH, pchTimer.lap() );
        }

        // 동시에 여는 TU 는 설정의 상한(`tuning.max_parallel_parses`)까지다 — TU 마다 공통 헤더 전체를 들어 하드웨어 스레드만큼 띄우면 메모리와 대역이 먼저 찬다.
        const uint32 maxWorkerCount = MathUtil::min( Process::getUsableProcessorCount(), _pSession->_config._maxParallelParses ); // 친화도 · 컨테이너 CPU 몫으로 줄인 수(최소 1)
        const uint32 workerCount    = static_cast<uint32>( MathUtil::min( static_cast<size_t>( maxWorkerCount ), inputCount ) );
        ParseQueue   queue;
        if ( queue._tasks.initialize( workerCount ) == false )
        {
            SW_LOG_ERROR_ID( "ReflectionPipeline.FailedInitializeTaskManager", "Failed to initialize TaskSubsystem." );
            return static_cast<int32>( inputCount );
        }

        if ( listPendingHeader.empty() == false )
        {
            const ModulePCH* pHeaderPCH = bSharedPCH ? &pch : nullptr;
            TaskHandle       handle     = queue._tasks.emplaceTask(
                "ParseHeaders",
                SW_DELEGATE_LAMBDA( TaskDelegate, [this, &listPendingHeader, pHeaderPCH, &queue]()
            { parseHeaders( listPendingHeader, pHeaderPCH, queue ); } ) );
            handle.submit();
        }

        // .cpp 는 첫 줄이 `pch.h` 라 번역 단위 비용이 거의 그 공통 앞부분이다. 문턱(`tuning.min_translation_units_for_pch`) 이상이면 `pch.h` 를 한 번 PCH 로 굽고
        // 모두 그것을 읽는다(언리얼 UBT 의 모듈 공유 PCH).
        const bool bBakePCH  = bSharedPCH == false && listPendingSource.size() >= static_cast<size_t>( _pSession->_config._minTranslationUnitsForPCH );
        const bool bPCHBaked = bBakePCH && openModulePCH( pch );
        if ( bBakePCH )
            addPhaseTime( parsephase::kPCH, pchTimer.lap() );
        // .cpp 는 한 TU 로 묶지 않는다. 내부 연결 이름(익명 이름공간 · static)과 using 지시문이 .cpp 끼리 부딪힌다(헤더만 읽는 UHT 는 없는 문제다).
        if ( bBakePCH && bPCHBaked == false )
            queue._errorCount.fetch_add( 1 ); // 까닭은 openModulePCH 가 남겼다. .cpp 입력도 같은 `pch.h` 로 시작하므로 PCH 없이 다시 하지 않는다
        else
            submitEach( listPendingSource, bSharedPCH || bPCHBaked ? &pch : nullptr, queue );

        queue._tasks.waitAll( "ReflectionPipeline" );
        queue._tasks.shutdown();
        // 스스로 구운 PCH 는 이번 실행의 인자 · 헤더로 구운 것이라 남겨 두지 않는다(모듈마다 수십 MB).
        if ( bPCHBaked && FileUtil::removeFile( pch._pchPath ).has_value() == false )
            SW_LOG_WARNING_ID( "ReflectionPipeline.ModulePCHNotRemoved", "Could not remove the module PCH %#.", pch._pchPath.str() );
        return queue._errorCount.load();
    }

    bool ReflectionPipeline::bakePCH( AbsolutePath& outPCHPath, vector<ManifestDependency>& outListDependency ) const
    {
        // 원본은 내용이 같으면 다시 쓰지 않는다. 출력 폴더 안이라 의존(스탬프 · depfile)에 들지 않는다.
        const AbsolutePath headerPath = _pParams->_outputDir.join( ReflectionPipelineInternal::kModulePCHHeaderName );
        if ( GeneratedFileUtil::writeIfChanged( headerPath, "#include \"pch.h\"\n" ) == false )
        {
            SW_LOG_ERROR_ID( "ReflectionPipeline.ModulePCHHeaderNotWritten", "Could not write the module PCH header %#.", headerPath.str() );
            return false;
        }
        // `-x c++-header` 는 설정의 `-x c++` 뒤에 와서 이긴다. 헤더로 파싱해야 PCH 로 쓸 수 있다.
        const vector<string> listHeaderArgument{ "-x", "c++-header" };
        ParserContext        context( _pSession->_config, false );
        if ( context.parse( headerPath.str(), _listIncludePath, {}, true, listHeaderArgument, CXTranslationUnit_ForSerialization ) == false )
        {
            SW_LOG_ERROR_ID( "ReflectionPipeline.ModulePCHNotParsed", "The module PCH (pch.h) did not parse - the .cpp inputs start with it, so fix the errors above." );
            return false;
        }
        outPCHPath = _pParams->_outputDir.join( ReflectionPipelineInternal::kModulePCHName );
        if ( context.save( outPCHPath.str() ) == false )
        {
            SW_LOG_ERROR_ID( "ReflectionPipeline.ModulePCHNotSaved", "Could not save the module PCH to %#.", outPCHPath.str() );
            return false;
        }
        outListDependency = ReflectionPipelineInternal::collectDependencies( context.getTranslationUnit(), _pParams->_outputDir, _runStartTime, _incrementalCheck );
        return true;
    }

    bool ReflectionPipeline::openModulePCH( ModulePCH& outPCH ) const
    {
        vector<ManifestDependency> listDependency;
        if ( _pParams->_sharedPCHPath.empty() )
        {
            if ( bakePCH( outPCH._pchPath, listDependency ) == false )
                return false;
        }
        else
        {
            // 의존은 PCH 파일 하나면 된다. 그 안의 헤더가 바뀌면 빌드 체계가 PCH 를 다시 구워 시각이 달라진다.
            outPCH._pchPath        = _pParams->_sharedPCHPath;
            const uint64 writeTime = _incrementalCheck.getDependencyWriteTime( outPCH._pchPath );
            if ( writeTime == 0 )
            {
                SW_LOG_ERROR_ID( "ReflectionPipeline.SharedPCHNotFound", "The shared PCH %# does not exist - the step that bakes it (--bake-pch) must run first.", outPCH._pchPath.str() );
                return false;
            }
            listDependency.push_back( ManifestDependency{ outPCH._pchPath, writeTime } );
        }

        const optional<uint64> listHash = _sharedDependency.write( listDependency );
        if ( listHash.has_value() == false )
            return false;
        outPCH._dependencyListHash = *listHash;
        for ( const ManifestDependency& dependency : listDependency )
        {
            outPCH._uniqueDependencyPath.insert( dependency._path.str() );
        }
        return true;
    }

    bool ReflectionPipeline::parseBatch( const vector<PendingInput>& listPending, const ModulePCH* pPCH, int32& outErrorCount ) const
    {
        // 묶음 TU 의 원본 — 입력 헤더를 차례로 include 한다. 디스크에 쓰지 않고 내용으로 넘긴다(입력 헤더들도 이미 읽은 내용으로).
        const string               batchPath = _pParams->_outputDir.join( ReflectionPipelineInternal::kBatchSourceName ).str();
        string                     batchSource;
        vector<AstVisitor::Target> listTarget;
        vector<ParserUnsavedFile>  listUnsaved;
        listTarget.reserve( listPending.size() );
        listUnsaved.reserve( listPending.size() + 1 );
        listUnsaved.push_back( ParserUnsavedFile{ &batchPath, &batchSource } );
        StringBuilder<constant::buffer::kMax8192> batchSourceText;
        for ( const PendingInput& pending : listPending )
        {
            const AbsolutePath& inputFile = *pending._pRecord->_pInputFile;
            batchSourceText.appendFormat( "#include \"%#\"\n", inputFile.str() );
            listTarget.push_back( AstVisitor::Target{ &inputFile.str(), &pending._content } );
            // PCH 안에 든 파일을 내용으로 덮으면 clang 이 PCH 를 거절한다. PCH 를 읽을 때는 입력 헤더를 디스크에서 읽는다.
            if ( pPCH == nullptr )
                listUnsaved.push_back( ParserUnsavedFile{ &inputFile.str(), &pending._content } );
        }
        batchSource = batchSourceText.toString();

        // clang 오류는 여기서 알리지 않는다 — 헤더마다 다시 파싱할 때 그 헤더의 오류로 나온다.
        ParserContext context( _pSession->_config, pPCH != nullptr );
        Stopwatch     phaseTimer;
        const bool    bParsed = context.parse( batchPath, _listIncludePath, listUnsaved, false, ReflectionPipelineInternal::makePCHArgs( pPCH != nullptr ? &pPCH->_pchPath : nullptr ) );
        addPhaseTime( parsephase::kParse, phaseTimer.lap() );
        if ( bParsed == false )
            return false;
        // PCH 안의 선언은 방문에 나오지 않는다. 그 안에 든 입력 헤더를 그대로 두면 오류 없이 빈 산출물이 된다.
        for ( const PendingInput& pending : listPending )
        {
            const AbsolutePath& inputFile = *pending._pRecord->_pInputFile;
            if ( pPCH == nullptr || ReflectionPipelineInternal::includesFile( context.getTranslationUnit(), inputFile ) )
                continue;
            SW_LOG_TRACE_ID( "ReflectionPipeline.InputInsidePCH", "%# is already inside the PCH; parsing the inputs without it.", inputFile.str() );
            return false;
        }

        AstVisitor visitor( context.getTranslationUnit(), *_pSession, listTarget );
        visitor.visit();
        addPhaseTime( parsephase::kVisit, phaseTimer.lap() );
        const vector<ParsedHeader>& listHeader = visitor.getParsedHeaders();
        // 묶음의 의존은 묶음 전체로 적는다. `#pragma once` 로 두 번째 include 는 새 파일 항목이 생기지 않아, 헤더별로 가르면 먼저 include 한
        // 헤더에만 붙는다 — 그러면 그 헤더만 다시 파싱되고 나머지는 옛 것을 든다.
        // 그래서 목록은 한 벌만 쓰고 헤더마다의 스탬프는 그 해시만 가리킨다.
        vector<uint64>             listSharedDependency;
        vector<ManifestDependency> listDependency = ReflectionPipelineInternal::collectDependencies( context.getTranslationUnit(), _pParams->_outputDir, _runStartTime, _incrementalCheck );
        if ( pPCH != nullptr )
            pPCH->shareDependencies( listDependency, listSharedDependency );
        const optional<uint64> batchListHash = _sharedDependency.write( listDependency );
        if ( batchListHash.has_value() == false )
        {
            outErrorCount += static_cast<int32>( listPending.size() ); // 의존을 적지 못한 산출물은 헤더가 바뀌어도 낡은 채 최신으로 보인다
            return true;
        }
        listSharedDependency.push_back( *batchListHash );
        for ( size_t index = 0; index < listPending.size(); ++index )
        {
            const AbsolutePath& inputFile = *listPending[index]._pRecord->_pInputFile;
            if ( index >= listHeader.size() || listHeader[index]._bHasError == SW_TRUE )
            {
                SW_LOG_ERROR_ID( "ReflectionPipeline.ASTAnalysisFailed", "AST analysis failed: %#", inputFile.str() );
                ++outErrorCount;
                continue;
            }
            if ( writeOutputs( *listPending[index]._pRecord, listHeader[index], listPending[index]._inputWriteTime, listSharedDependency, {} ) == false )
                ++outErrorCount;
        }
        addPhaseTime( parsephase::kEmit, phaseTimer.lap() );
        return true;
    }

    bool ReflectionPipeline::parseAndGenerate( const PendingInput& pending, const ModulePCH* pPCH ) const
    {
        const AbsolutePath&   inputFile = *pending._pRecord->_pInputFile;
        const GeneratedPaths& paths     = pending._pRecord->_paths;
        SW_LOG_TRACE_ID( "ReflectionPipeline.Parsing", "── Parsing: %#", inputFile.str() );

        ParserContext                   context( _pSession->_config, pPCH != nullptr ); // PCH 를 받는 입력은 .cpp 뿐이라 대상이 PCH 안에 있을 수 없다
        const vector<ParserUnsavedFile> listUnsaved{
            ParserUnsavedFile{ &inputFile.str(), &pending._content }
        };
        Stopwatch  phaseTimer;
        const bool bParsed = context.parse( inputFile.str(), _listIncludePath, listUnsaved, true, ReflectionPipelineInternal::makePCHArgs( pPCH != nullptr ? &pPCH->_pchPath : nullptr ) );
        addPhaseTime( parsephase::kParse, phaseTimer.lap() );
        if ( bParsed == false )
        {
            SW_LOG_ERROR_ID( "ReflectionPipeline.ParseFailed", "Parse failed: %#", inputFile.str() );
            return false;
        }

        AstVisitor visitor( context.getTranslationUnit(), *_pSession, {
                                                                          AstVisitor::Target{ &inputFile.str(), &pending._content }
        } );
        const bool bVisited = visitor.visit() && visitor.hasError() == false;
        addPhaseTime( parsephase::kVisit, phaseTimer.lap() );
        if ( bVisited == false )
        {
            SW_LOG_ERROR_ID( "ReflectionPipeline.ASTAnalysisFailed", "AST analysis failed: %#", inputFile.str() );
            return false;
        }

        // .cpp 의 등록 코드는 그 .cpp 가 include 하는 inl 에만 있다. include 를 빠뜨리면 컴파일 · 링크는 되고 형식만 조용히 등록되지 않으므로 여기서 멈춘다.
        // 글자를 찾지 않고 번역 단위가 그 파일을 실제로 읽었는지 본다(주석 · `#if 0` 아래의 include 는 읽지 않은 것이다).
        const ParsedHeader& parsed         = visitor.getParsedHeaders().front();
        const bool          bHasReflection = parsed._listType.empty() == false || parsed._listEnum.empty() == false;
        const bool          bNeedsInline   = paths.isInline() && bHasReflection;
        if ( bNeedsInline && ReflectionPipelineInternal::includesFile( context.getTranslationUnit(), paths._cppPath ) == false )
        {
            SW_LOG_ERROR_ID( "ReflectionPipeline.InlineNotIncluded", "%# has reflected types but does not include \"%#\" - add that include at the end of the file, at global scope (the registrations are generated there)",
                             inputFile.str(), PathUtil::getFileNamePart( paths._cppPath.str() ) );
            return false;
        }

        vector<uint64>             listSharedDependency;
        vector<ManifestDependency> listDependency = ReflectionPipelineInternal::collectDependencies( context.getTranslationUnit(), _pParams->_outputDir, _runStartTime, _incrementalCheck );
        if ( pPCH != nullptr )
            pPCH->shareDependencies( listDependency, listSharedDependency );
        const bool bWritten = writeOutputs( *pending._pRecord, parsed, pending._inputWriteTime, listSharedDependency, listDependency );
        addPhaseTime( parsephase::kEmit, phaseTimer.lap() );
        return bWritten;
    }

    void ReflectionPipeline::submitEach( const vector<PendingInput>& listPending, const ModulePCH* pPCH, ParseQueue& inoutQueue ) const
    {
        for ( const PendingInput& pending : listPending )
        {
            const PendingInput* pPending = &pending;
            TaskHandle          handle   = inoutQueue._tasks.emplaceTask(
                "ParseInput",
                SW_DELEGATE_LAMBDA( TaskDelegate, [this, pPending, pPCH, &inoutQueue]()
            {
                if ( parseAndGenerate( *pPending, pPCH ) == false )
                    inoutQueue._errorCount.fetch_add( 1 );
            } ) );
            handle.submit();
        }
    }

    bool ReflectionPipeline::writeOutputs( InputRecord& record, const ParsedHeader& parsed, uint64 inputWriteTime, const vector<uint64>& listSharedDependency,
                                           const vector<ManifestDependency>& listDependency ) const
    {
        const AbsolutePath&   inputFile = *record._pInputFile;
        const GeneratedPaths& paths     = record._paths;
        LayoutSchemaGenerator layoutSchema( parsed, inputFile.str() );
        const bool            bLayoutPlanned = layoutSchema.makePlan();
        const bool            bHasReflection = parsed._listType.empty() == false || parsed._listEnum.empty() == false;
        if ( _pParams->_bDump && bHasReflection )
            ReflectionPipelineInternal::printDump( parsed, inputFile.str(), layoutSchema );
        if ( bLayoutPlanned == false )
        {
            SW_LOG_ERROR_ID( "ReflectionPipeline.CodeGenerationFailedLayout", "Code generation failed (layout schema annotations): %#", inputFile.str() );
            return false;
        }

        const CodeGenerator generator( parsed, layoutSchema, inputFile.str(), *_pSession, _pParams->_moduleName );
        vector<string>      listFlagEnum;
        if ( generator.collectFlagEnums( listFlagEnum ) == false )
        {
            SW_LOG_ERROR_ID( "ReflectionPipeline.CodeGenerationFailed", "Code generation failed: %#", inputFile.str() );
            return false;
        }

        // 다른 헤더가 이미 이 이름으로 썼는가. 생성 파일 이름은 소스의 파일 이름만 으로 짓는다
        // (`GeneratedPaths::make`). 그래서 한 모듈 안에 같은 이름의 헤더가 둘 있으면 나중에 도는 쪽이 앞의 것을
        // 덮고, 앞 헤더의 타입들은 아무 말 없이 등록되지 않는다. 증상은 한참 뒤 "씬이 그 컴포넌트를 못 찾는다" 로
        // 나타나서 원인을 여기서 찾기 어렵다. 머리에 적어 둔 소스 경로로 그 상황을 잡는다.
        //
        // 헤더를 옮긴 경우(옛 경로가 더는 없다)는 정상이므로 조용히 덮어쓴다. 그러지 않으면 파일을 옮길 때마다 빌드가 막힌다.
        // 앞 주인은 그 산출물의 스탬프가 안다(스탬프가 없으면 자리 표시자 - 주인이 없다).
        if ( record._manifest.has_value() )
        {
            // 대소문자만 바뀐 폴더 이름(`GUI` → `GUI`)은 같은 파일이다 — Windows 에서는 옛 철자로도 exists 가 참이다.
            const AbsolutePath& recordedSource = record._manifest->_sourcePath;
            const bool          bOtherOwner    = recordedSource.empty() == false && recordedSource.isSamePath( inputFile ) == false &&
                                                 FileUtil::exists( recordedSource );
            if ( bOtherOwner )
            {
                SW_LOG_ERROR_ID( "ReflectionPipeline.GeneratedFileNameCollision", "Generated file name collision: '%#' and '%#' both generate '%#'. "
                                                                                  "Two reflected headers in the same module cannot share a file name.",
                                 recordedSource.str(), inputFile.str(), paths._cppPath.str() );
                return false;
            }
        }

        GeneratedManifest manifest;
        manifest._sourcePath           = inputFile;
        manifest._inputWriteTime       = inputWriteTime;
        manifest._argsHash             = _incrementalCheck.getArgsHash();
        manifest._listSharedDependency = listSharedDependency;
        manifest._listDependency       = listDependency;
        for ( size_t typeIndex = 0; typeIndex < parsed._listType.size(); ++typeIndex )
        {
            // 개발 전용 형식은 배포 구성에 없다 — 형식 목록 · 레이아웃 스키마 목록(배포 산출물을 읽는 곳)에 싣지 않는다.
            if ( parsed._listType[typeIndex]._bDevReflect == SW_TRUE )
                continue;
            manifest._listTypeLine.push_back( ReflectionPipelineInternal::makeTypeLine( parsed._listType[typeIndex]._fullyQualifiedName, parsed._listType[typeIndex]._name ) );
            manifest._listLayoutSchema.push_back( layoutSchema.makeSchemaLine( typeIndex ) );
            for ( const ParsedPropertyInfo& prop : parsed._listType[typeIndex]._listProperty )
            {
                if ( prop._bAssetPath == SW_FALSE )
                    continue;
                // 속성으로 읽는 문서(`XMLFields::readProperties`)는 C++ 이름이 아니라 속성 이름(`_shaderPath` → `shaderPath`)으로 적는다. 그 이름과 별칭도 낸다.
                const string        attribute = prop.getAttributeName();
                vector<string_view> listFieldName{ prop._name };
                if ( attribute != prop._name )
                    listFieldName.push_back( attribute );
                for ( const string& alias : prop._listAlias )
                {
                    listFieldName.push_back( alias );
                }
                // 한 줄은 `<이름>\t<대상>\t<쓰임>` 이다. 쓰임 `write` 는 참조 검사가 있는지 보지 않는 쓰는 자리다(PROPERTY(WriteTarget)).
                const string      target = prop._assetType.empty() ? string( "-" ) : prop._assetType;
                const string_view use    = prop._bWriteTarget == SW_TRUE ? string_view( "write" ) : string_view( "read" );
                for ( const string_view name : listFieldName )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "%#\t%#\t%#", name, target, use );
                    manifest._listAssetProperty.push_back( textBuilder.toString() );
                }
            }
        }
        for ( const ParsedEnumInfo& enumInfo : parsed._listEnum )
        {
            manifest._listTypeLine.push_back( ReflectionPipelineInternal::makeTypeLine( enumInfo._fullyQualifiedName, enumInfo._name ) );
        }
        // .cpp 의 열거형도 우산(FlagOps.gen.h)에 오른다 — 우산은 타깃의 모든 TU 앞에 오므로 그 .cpp 끝의 생성 코드와 달리 쓰는 곳보다 먼저 보인다.
        manifest._listFlagEnum  = std::move( listFlagEnum );
        const string sourceText = paths.isInline() ? generator.makeInlineText() : generator.makeSourceText();
        const bool   bWritten   = GeneratedFileUtil::writeIfChanged( paths._cppPath, sourceText ) &&
                                  ( paths.isInline() || GeneratedFileUtil::writeIfChanged( paths._editorMetadataPath, generator.makeEditorMetadataText() ) ) &&
                                  manifest.write( paths._manifestPath );
        if ( bWritten == false )
        {
            SW_LOG_ERROR_ID( "ReflectionPipeline.CodeGenerationFailed", "Code generation failed: %#", inputFile.str() );
            // 스탬프를 쓰기 전에 멈췄을 수 있다. 디스크에 남은 것을 다시 본다(목록은 디스크와 같은 사실을 쓴다).
            record._manifest = ReflectionPipelineInternal::readManifest( paths._manifestPath );
            return false;
        }
        record._manifest = std::move( manifest );
        return true;
    }

    bool ReflectionPipeline::writeDepfile( const vector<InputRecord>& listInput ) const
    {
        if ( _pParams->_depfilePath.empty() )
            return true;

        vector<string>        listTarget;
        vector<string>        listDependency;
        unordered_set<uint64> uniqueListHash; // 묶음의 입력은 같은 목록을 가리킨다. 목록마다 한 번만 더한다
        const auto            appendPaths = [&listDependency]( const vector<ManifestDependency>& listSource )
        {
            for ( const ManifestDependency& dependency : listSource )
            {
                listDependency.push_back( dependency._path.str() );
            }
        };
        for ( const InputRecord& record : listInput )
        {
            const GeneratedPaths& paths = record._paths;
            listTarget.push_back( paths._cppPath.str() );
            if ( paths.isInline() == false )
                listTarget.push_back( paths._editorMetadataPath.str() );
            if ( record._manifest.has_value() == false )
                continue; // 스탬프가 없으면(이번 실행에 실패한 입력) 더할 의존이 없다 - 실패는 이미 오류로 셌다
            appendPaths( record._manifest->_listDependency );
            for ( const uint64 listHash : record._manifest->_listSharedDependency )
            {
                const vector<ManifestDependency>* pShared = uniqueListHash.insert( listHash ).second ? _sharedDependency.find( listHash ) : nullptr;
                if ( pShared != nullptr ) // 읽지 못한 목록은 이번 실행에 실패한 입력의 옛 스탬프만 가리킨다 - 실패는 이미 오류로 셌다
                    appendPaths( *pShared );
            }
        }
        if ( _pParams->_bFlagOps )
            listTarget.push_back( _pParams->_outputDir.join( sw::config::kFileReflectionFlagOps ).str() );
        listTarget.push_back( _pParams->_intermediateDir.join( sw::config::kFileReflectedTypesList ).str() );
        listTarget.push_back( _pParams->_intermediateDir.join( sw::config::kFileAssetReferenceFieldList ).str() );
        return writeDepfile( listTarget, std::move( listDependency ) );
    }

    bool ReflectionPipeline::writeDepfile( const vector<string>& listTarget, vector<string> listDependency ) const
    {
        if ( _pParams->_depfilePath.empty() )
            return true;
        VectorUtil::sortUnique( listDependency );

        // 목표는 이 단계의 모든 산출물(CMake 의 OUTPUT 과 같은 목록), 의존은 스탬프들의 합. 경로는 절대 · 슬래시.
        StringBuilder<constant::buffer::kMax8192> text;
        for ( const string& target : listTarget )
        {
            text.appendFormat( "%# ", ReflectionPipelineInternal::escapeDepfilePath( target ) );
        }
        text.append( ':' );
        for ( const string& dependency : listDependency )
        {
            text.appendFormat( " \\\n  %#", ReflectionPipelineInternal::escapeDepfilePath( dependency ) );
        }
        text.append( '\n' );
        if ( GeneratedFileUtil::writeIfChanged( _pParams->_depfilePath, text.view() ) == false )
        {
            SW_LOG_ERROR_ID( "ReflectionPipeline.FailedWriteDepfile", "Failed to write depfile %#", _pParams->_depfilePath.str() );
            return false;
        }
        return true;
    }

    void ReflectionPipeline::removeUnreferencedDependencyLists( const vector<InputRecord>& listInput ) const
    {
        unordered_set<uint64> uniqueReferencedHash;
        for ( const InputRecord& record : listInput )
        {
            if ( record._manifest.has_value() == false )
                continue;
            for ( const uint64 listHash : record._manifest->_listSharedDependency )
            {
                uniqueReferencedHash.insert( listHash );
            }
        }
        _sharedDependency.removeUnreferenced( uniqueReferencedHash );
    }

    /**
     * @details 진단 파일입니다. 빌드는 읽지 않으므로 CMake 산출물 목록에 넣지 않습니다. 스키마 해시가 왜 바뀌었는지 빌드 두 개의 이 파일을
     *          비교해 봅니다. 판정 줄은 생성기가 스탬프에 적은 사실이다(이번 실행에 최신이라 다시 쓰지 않은 입력도 스탬프에 남아 있다).
     */
    bool ReflectionPipeline::writeLayoutSchemaList( const vector<InputRecord>& listInput ) const
    {
        vector<string> listLine;
        if ( ReflectionPipelineInternal::collectManifestLines( listInput, &GeneratedManifest::_listLayoutSchema, layoutschema::kSchemaListFile, listLine ) == false )
            return false;
        return GeneratedFileUtil::writeIfChanged( _pParams->_intermediateDir.join( layoutschema::kSchemaListFile ), listLine );
    }

    bool ReflectionPipeline::writeReflectedTypesList( const vector<InputRecord>& listInput ) const
    {
        vector<string> listLine;
        if ( ReflectionPipelineInternal::collectManifestLines( listInput, &GeneratedManifest::_listTypeLine, sw::config::kFileReflectedTypesList, listLine ) == false )
            return false;
        VectorUtil::sortUnique( listLine );
        if ( ReflectionPipelineInternal::validateShortNameCollision( listLine, _pParams->_moduleName ) == false )
            return false;
        // 목록의 줄은 `<정규 이름>\t<모듈>` 이다 — 등록 이름 자리를 모듈로 바꾼다.
        for ( string& line : listLine )
        {
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "%#\t%#", string_view( line ).substr( 0, line.find( '\t' ) ), _pParams->_moduleName );
            line = textBuilder.toString();
        }
        return GeneratedFileUtil::writeIfChanged( _pParams->_intermediateDir.join( sw::config::kFileReflectedTypesList ), listLine );
    }

    bool ReflectionPipeline::writeAssetFieldList( const vector<InputRecord>& listInput ) const
    {
        vector<string> listLine;
        if ( ReflectionPipelineInternal::collectManifestLines( listInput, &GeneratedManifest::_listAssetProperty, sw::config::kFileAssetReferenceFieldList, listLine ) == false )
            return false;
        VectorUtil::sortUnique( listLine );
        return GeneratedFileUtil::writeIfChanged( _pParams->_intermediateDir.join( sw::config::kFileAssetReferenceFieldList ), listLine );
    }

    void ReflectionPipeline::addPhaseTime( const utf8* pPhaseName, const Duration elapsed ) const
    {
        scoped_lock<mutex> lock( _phaseMutex );
        _phaseTimings.add( pPhaseName, elapsed );
    }

    void ReflectionPipeline::logPhaseTimes( const size_t parsedCount, const float64 totalSeconds ) const
    {
        constexpr float64 kMsPerSecond = static_cast<float64>( constant::time::kMillisecondsPerSecond );
        const utf8* const kArrPhase[]  = { parsephase::kSetup, parsephase::kCheck, parsephase::kPCH, parsephase::kParse, parsephase::kVisit, parsephase::kEmit, parsephase::kLists };
        float64           arrMs[SW_COUNT_OF( kArrPhase )]{};
        // 잠금을 쥔 채 로그를 쓰지 않는다(로그 백엔드가 잠금 아래 로그를 단언한다) — 값만 베끼고 놓는다.
        {
            scoped_lock<mutex> lock( _phaseMutex );
            for ( size_t phaseIndex = 0; phaseIndex < SW_COUNT_OF( kArrPhase ); ++phaseIndex )
            {
                arrMs[phaseIndex] = _phaseTimings.findDuration( kArrPhase[phaseIndex] ).toSeconds() * kMsPerSecond;
            }
        }
        SW_LOG_INFO_ID( "ReflectionParser.PhaseTime", "Module %# (%# of %# input(s) parsed): total %# ms, setup %# ms, check %# ms, pch %# ms, parse %# ms, visit %# ms, emit %# ms, lists %# ms",
                        _pParams->_moduleName, parsedCount, _pParams->_listInputFile.size(), totalSeconds * kMsPerSecond, arrMs[0], arrMs[1], arrMs[2], arrMs[3], arrMs[4], arrMs[5],
                        arrMs[6] );
    }

    /**
     * @details 이 파일은 타깃의 모든 TU 에 `/FI` 로 강제 include 됩니다. 트레이트는 열거형이 보이는 곳이면 어디서나 함께
     *          보여야 하기 때문입니다. 그래서 원본 헤더는 절대 들이지 않습니다 — 들이면 그 헤더가 끌어오는 것이 모든 TU 에 들어가
     *          다른 헤더들의 include 누락을 통째로 가립니다. 그래서 열거형을 전방 선언해 특수화합니다(`CodeGenerator::emitFlagTrait`).
     */
    bool ReflectionPipeline::writeFlagOpsUmbrella( const vector<InputRecord>& listInput ) const
    {
        // 트레이트 줄은 스탬프가 안다 - 생성 글에서 표식 글자를 찾지 않는다. 스탬프가 없는 입력은 이번 실행에 실패한 것이다(이미 오류로 셌다).
        vector<string> listFlagEnum;
        for ( const InputRecord& record : listInput )
        {
            if ( record._manifest.has_value() )
                listFlagEnum.insert( listFlagEnum.end(), record._manifest->_listFlagEnum.begin(), record._manifest->_listFlagEnum.end() );
        }

        if ( _pParams->_bFlagOps == false )
        {
            if ( listFlagEnum.empty() )
                return true;
            SW_LOG_ERROR_ID( "ReflectionPipeline.FlagOpsNotRequested", "Target '%#' declares ENUM(Flags) (%#) but CMake did not ask for FlagOps.gen.h - re-run cmake configure.",
                             _pParams->_moduleName, listFlagEnum.front() );
            return false;
        }

        CodeEmitBuffer buffer;
        CodeEmit       emit( buffer );
        emit.line( sw::config::kTextReflectionBanner );
        emit.line( emitdirective::kPragmaOnce );
        emit.blank();
        emit.line( emitdirective::kIfndefParser );
        if ( listFlagEnum.empty() )
            emit.line( emitdirective::kNoEnumFlags );
        else
            emit.line( "#include \"Core/Base/EnumUtil.h\"" );
        for ( const string& flagEnum : listFlagEnum )
        {
            CodeGenerator::emitFlagTrait( emit, flagEnum );
        }
        emit.line( emitdirective::kEndif );

        return GeneratedFileUtil::writeIfChanged( _pParams->_outputDir.join( sw::config::kFileReflectionFlagOps ), buffer.view() );
    }
} // namespace sw
