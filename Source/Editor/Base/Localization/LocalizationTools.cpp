#include "pch.h"

#include "Editor/Base/Localization/LocalizationTools.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/SourcePathUtil.h"
#include "Core/Container/set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/FormatString.h"
#include "Core/String/MarkupToken.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Asset/EditorContentScan.h"
#include "Editor/Base/Asset/EditorFileTransaction.h"
#include "Editor/Base/Config/EditorDefaultAssets.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Localization/PortableObjectFile.h"
#include "Editor/Base/Localization/TranslationMemory.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Text/Localization/CultureInfo.h"
#include "Engine/Text/Localization/LocalizationProject.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct LocalizationToolsInternal
        {
            static constexpr string_view kArrCodeExtension[] = { ".h", ".cpp", ".inl" };

            /**
             * @brief 에셋 id(파일 · 폴더) 또는 절대 경로를 디스크의 절대 경로로 바꿉니다. 둘 중 무엇인지는 글의 모양이 정한다(엄격한 절대 경로인지). 못 풀면 빈 글이다.
             * @details 전역 id(`game/…`)는 활성 게임과 상관없이 그 위치다. 도구는 모든 팩을 다루며 붙인 도메인도 같은 경로 해석을 사용한다.
             */
            static DiskPath resolveAbsolutePath( string_view path )
            {
                return editor::EditorPaths::resolveReadPath( path ).value_or( DiskPath{} );
            }

            /** @brief @p folder 아래(하위 폴더 포함)의 프로젝트 파일을 이름 차례로 @p inoutListProjectPath 뒤에 더합니다. 이미 있는 것과 없는 폴더는 건너뛴다. */
            static void appendFolderProjects( const DiskPath& folder, vector<string>& inoutListProjectPath )
            {
                vector<DiskPath> listFile;
                const bool       bFolder = folder.empty() == false && FileUtil::isFolder( folder );
                if ( bFolder == false || editor::EditorContentScan::collectFiles( folder, ".xml", listFile, ScanDepth::Recursive ) == false )
                    return;
                VectorUtil::sort( listFile );
                for ( const DiskPath& filePath : listFile )
                {
                    const bool bProject = StringUtil::endsWith( filePath.str(), LocalizationProject::kExtension, TextCase::IgnoreCase );
                    const bool bListed  = bProject && ContainerUtil::containsIf( inoutListProjectPath, [&filePath]( const string& listed )
                    { return PathUtil::isSameDiskPath( listed, filePath.str() ); } ); // 훑은 표기와 설정 표기는 대소문자가 다를 수 있다
                    if ( bProject && bListed == false )
                        inoutListProjectPath.push_back( PathUtil::normalizeSeparators( filePath.str() ) );
                }
            }

            static void applyAssetRule( const LocalizationAssetRule& rule, const XMLNode& node, TextGatherer& gatherer, string_view origin, uint32 depth )
            {
                if ( gatherer.allowsXMLDepth( origin, depth ) == false )
                    return;
                const utf8* pName = node.getName();
                for ( const string& element : rule._listElement )
                {
                    if ( pName == nullptr || element != pName )
                        continue;
                    const string_view value = node.getAttributeText( rule._attribute.c_str() );
                    if ( value.empty() )
                        continue;
                    switch ( rule._type )
                    {
                        case LocalizationAssetValueType::Text:
                        {
                            gatherer.addTextOrKey( value, rule._context, origin );
                            break;
                        }
                        case LocalizationAssetValueType::Key:
                        {
                            gatherer.addKeyReference( value, origin );
                            break;
                        }
                        case LocalizationAssetValueType::NotText:
                        {
                            break;
                        }
                        case LocalizationAssetValueType::TextList:
                        {
                            for ( string_view rest = value; rest.empty() == false; )
                            {
                                const size_t      comma = rest.find( ',' );
                                const string_view item  = StringUtil::trim( rest.substr( 0, comma ) );
                                if ( item.empty() == false )
                                    gatherer.addTextOrKey( item, rule._context, origin );
                                rest = comma == string_view::npos ? string_view{} : rest.substr( comma + 1 );
                            }
                            break;
                        }
                    }
                }
                for ( const XMLNode child : node.children() )
                {
                    applyAssetRule( rule, child, gatherer, origin, depth + 1 );
                }
            }

            /** @brief 파일 @p origin 의 원소 @p pElement 속성 @p pAttribute 를 다루는 규칙 줄이 @p project 에 있는지입니다(`NotText` 줄도 다루는 줄이다). */
            static bool hasAssetRule( const LocalizationProject& project, string_view origin, const utf8* pElement, const utf8* pAttribute )
            {
                return ContainerUtil::containsIf( project._listAssetRule, [&]( const LocalizationAssetRule& rule )
                {
                    const bool bSameAttribute = rule._attribute == pAttribute && StringUtil::endsWith( origin, rule._fileSuffix, TextCase::IgnoreCase );
                    return bSameAttribute && ContainerUtil::containsIf( rule._listElement, [pElement]( const string& element )
                    { return element == pElement; } );
                } );
            }

            /**
             * @brief 카탈로그 원소 @p node 아래에서 규칙 줄이 없는 속성 값이 사람이 읽는 글로 보이면(`TextGatherer::isLikelyUserFacingText`) 경고 글을 @p outListWarning 에 모읍니다.
             * @details 카탈로그 정의는 형식 이름이 아니라 원소 이름(`<Food name>`)으로 적혀 리플렉션 수집(`Meta = "Localizable"`)이 닿지 않는다. 규칙 줄을 잊은 확장자의 글은
             *          오류 없이 번역 표 밖에 남았다(`.actionplatformer.xml` · `.runupgrades.xml`). 이름이 리플렉션 형식인 원소는 `gatherReflectedXML` 이 같은 추정으로 본다.
             *          한 파일의 같은 원소 · 속성은 한 번만 알린다(@p inoutUniqueSeen).
             */
            static void collectMissingRuleText( const LocalizationProject& project, const XMLNode& node, string_view origin, uint32 depth, set<string>& inoutUniqueSeen, vector<string>& outListWarning )
            {
                if ( TextGatherer::kXMLLimits.allowsDepth( depth ) == false )
                    return; // 깊이 오류는 규칙 · 리플렉션 훑기가 알린다
                const utf8* pName           = node.getName();
                const bool  bCatalogElement = StringUtil::isNullOrEmpty( pName ) == false && editor::EditorSubsystem::getSubsystem<TypeRegistry>().findType( hashed_string( pName ) ) == nullptr;
                for ( XMLNode::Attribute attribute = bCatalogElement ? node.getFirstAttribute() : XMLNode::Attribute{}; attribute.isValid(); attribute = attribute.getNext() )
                {
                    const string_view value = node.getAttributeText( attribute.getName() );
                    if ( TextGatherer::isLikelyUserFacingText( value ) == false || hasAssetRule( project, origin, pName, attribute.getName() ) )
                        continue;
                    StringBuilder<constant::buffer::kMax256> seenKey;
                    seenKey.appendFormat( "%# %#", pName, attribute.getName() );
                    if ( inoutUniqueSeen.insert( seenKey.toString() ).second == false )
                        continue;
                    fixed_string<constant::buffer::kMax512> warningText;
                    formatstring( warningText, "possible user-facing text in <%# %#>: '%#' - add an assetRules line for it to the localization project (type \"Text\", or \"NotText\" if it is not translated)", pName,
                                  attribute.getName(), value );
                    outListWarning.push_back( warningText.toString() );
                }
                for ( const XMLNode child : node.children() )
                {
                    collectMissingRuleText( project, child, origin, depth + 1, inoutUniqueSeen, outListWarning );
                }
            }

            /**
             * @brief @p root 가 카탈로그 루트(쿠킹 루트 `DataCatalogReferenceRules::isCookedRoot` — `XMLCatalog` 의 루트는 선언에서 저절로 든다)면 규칙 없는 글 후보를 경고로 남깁니다.
             * @details 경고는 확인 모드(`--check-text`)를 지게 한다 — 새 카탈로그의 화면 글에 규칙 줄을 더하거나 `NotText` 로 적어야 통과한다. 후보가 없는 파일은 표를 읽지 않는다.
             */
            static void reportMissingRuleText( const LocalizationProject& project, const XMLNode& root, TextGatherer& gatherer, string_view origin )
            {
                set<string>    uniqueSeen;
                vector<string> listWarning;
                collectMissingRuleText( project, root, origin, 0, uniqueSeen, listWarning );
                if ( listWarning.empty() )
                    return;
                const shared_ptr<const DataCatalogReferenceRules> pCatalogRules = DataCatalogReferenceRules::load(); // 못 읽으면 표 읽기가 오류를 남겼다
                const utf8*                                       pRootName     = root.getName();
                const bool                                        bCatalogRoot  = pCatalogRules != nullptr && StringUtil::isNullOrEmpty( pRootName ) == false && pCatalogRules->isCookedRoot( pRootName );
                if ( bCatalogRoot == false )
                    return;
                for ( const string& warning : listWarning )
                {
                    gatherer.addIssue( origin, warning, LogLevel::Warning );
                }
            }

            /** @brief 리치 텍스트 태그 열입니다(순서대로, 여는 태그는 `이름`, 닫는 태그는 `/이름` — 값은 뺀다). */
            static vector<string> collectTagSequence( string_view markup )
            {
                vector<string> listTag;
                size_t         offset = 0;
                MarkupToken    token{};
                while ( MarkupToken::read( markup, offset, token ) )
                {
                    if ( token._type == MarkupToken::Type::OpenTag )
                    {
                        listTag.emplace_back( token._name );
                    }
                    else if ( token._type == MarkupToken::Type::CloseTag )
                    {
                        StringBuilder<constant::buffer::kMax64> closeTag;
                        closeTag.appendFormat( "/%#", token._name );
                        listTag.push_back( closeTag.toString() );
                    }
                }
                return listTag;
            }

            /** @brief 번역 하나를 원문과 대조해 검사합니다. 구문, 자리 표시자 이름, 리치 텍스트 태그 열, 최대 길이를 봅니다. */
            static void validateTranslation( const string& culture, const string& key, const SourceTextEntry& source, const TranslationEntry& translation,
                                             TextGatherReport& inoutReport )
            {
                // 문제가 없는 번역이 대부분이라 위치 글은 문제를 적을 때만 만든다.
                const auto makeLocation = [&]
                {
                    StringBuilder<constant::buffer::kMax256> locationBuilder;
                    locationBuilder.appendFormat( "%#:%#", culture, key );
                    return locationBuilder.toString();
                };
                const expected<void> valid = TextFormatter::validatePattern( translation._text );
                if ( valid.has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> messageBuilder;
                    messageBuilder.appendFormat( "translation is not a valid message pattern: %#", valid.error().detail() );
                    inoutReport._listIssue.push_back( { makeLocation(), messageBuilder.toString(), LogLevel::Error } );
                    return;
                }
                vector<string> listSourceName;
                vector<string> listTranslationName;
                TextFormatter::collectArgumentNames( source._source, listSourceName );
                TextFormatter::collectArgumentNames( translation._text, listTranslationName );
                if ( listSourceName != listTranslationName )
                    inoutReport._listIssue.push_back( { makeLocation(), "translation arguments differ from the source arguments", LogLevel::Warning } );
                if ( collectTagSequence( source._source ) != collectTagSequence( translation._text ) )
                    inoutReport._listIssue.push_back( { makeLocation(), "translation rich text tags differ from the source tags", LogLevel::Warning } );
                const uint32 length = StringUtil::countCodepoints( translation._text );
                if ( source._maxLength != 0 && length > source._maxLength )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "translation is %# characters, over maxLength %#", length, source._maxLength );
                    inoutReport._listIssue.push_back( { makeLocation(), textBuilder.toString(), LogLevel::Warning } );
                }
            }

            /** @brief 번역 메모리 경로(`<프로젝트 폴더>/tm/<culture>.tm.xml`)입니다. */
            static DiskPath makeMemoryPath( const DiskPath& projectPath, string_view culture )
            {
                StringBuilder<constant::buffer::kMax256> fileNameBuilder;
                fileNameBuilder.appendFormat( "%#/%#%#", TranslationMemory::kFolderName, CultureTable::normalizeCode( culture ), TranslationMemory::kExtension );
                return LocalizationProject::makeSiblingPath( projectPath, fileNameBuilder.view() );
            }

            /** @brief 번역 메모리를 읽습니다. 없으면 빈 메모리입니다. 읽지 못하면 문제로 알리고 false 를 반환합니다. */
            [[nodiscard]] static bool loadMemory( const DiskPath& path, string_view culture, TranslationMemory& outMemory, TextGatherReport& inoutReport )
            {
                outMemory = TranslationMemory{};
                outMemory.setCulture( culture );
                if ( FileUtil::exists( path ) == false )
                    return true;
                const expected<void> read = outMemory.loadFromFile( path );
                if ( read.has_value() == false )
                {
                    inoutReport._listIssue.push_back( { path.str(), StringUtil::toString( read.error() ), LogLevel::Error } );
                    return false;
                }
                return true;
            }

            /** @brief 명령 @p pCommand(`ExportPo` · `ImportPo`)가 쓸 번역 메모리를 읽습니다. 깨졌으면 문제를 오류 로그로 남기고 false 입니다(빈 메모리로 이어 가지 않는다). */
            [[nodiscard]] static bool loadMemoryOrLog( const DiskPath& path, string_view culture, const utf8* pCommand, TranslationMemory& outMemory )
            {
                TextGatherReport report;
                if ( loadMemory( path, culture, outMemory, report ) )
                    return true;
                for ( const TextGatherIssue& issue : report._listIssue )
                {
                    SW_LOG_ERROR_ID( "LocalizationTools.TranslationMemoryCannotRead", "[%#] translation memory '%#' cannot be read: %#", pCommand, issue._location.c_str(), issue._message.c_str() );
                }
                return false;
            }

            /** @brief 번역 표 @p path 를 @p outTranslation 에 읽습니다. 파일이 없으면 @p culture 의 빈 표입니다(아직 번역이 없다). */
            [[nodiscard]] static expected<void> loadTranslation( const DiskPath& path, string_view culture, TranslationTable& outTranslation )
            {
                outTranslation.setCulture( culture );
                return FileUtil::exists( path ) ? outTranslation.loadFromFile( path ) : expected<void>{};
            }

            /** @brief PO 파일 @p poPath 를 @p outFile 로 읽습니다. 열지 못하거나 풀지 못하면 오류 로그를 남기고 false 입니다. */
            [[nodiscard]] static bool readPortableObject( const DiskPath& poPath, PortableObjectFile& outFile )
            {
                string text;
                if ( FileUtil::readTextFile( poPath, text ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "LocalizationTools.CannotReadFileCould", "[ImportPo] '%#' cannot be read: the file could not be opened", poPath.str() );
                    return false;
                }
                const expected<void> parsed = outFile.parse( text );
                if ( parsed.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "LocalizationTools.CannotRead", "[ImportPo] '%#' cannot be read: %#", poPath.str(), parsed.error() );
                    return false;
                }
                return true;
            }

            /**
             * @brief PO 항목 @p entry 가 번역 표에 없는 편집이면 true 입니다 — 글이 다르거나, 확인을 뗐거나(지금 원문의 fuzzy), 번역가 메모가 다르다.
             * @details 표를 쓰는 길은 있는 PO 를 함께 다시 쓰므로(`refreshProjectPo`) 표보다 앞선 것은 사람이 PO 에 적은 것뿐이다. 비운 번역은 가져오기도 건너뛰므로 편집으로 보지 않는다.
             */
            static bool isPoOnlyEdit( const PortableObjectFile::Entry& entry, const map<string, const SourceTextEntry*>& mapSource, const TranslationTable& translation )
            {
                if ( entry._translation.empty() )
                    return false;
                const TranslationEntry* const pTranslation = translation.findEntry( entry._context );
                if ( pTranslation == nullptr || pTranslation->_text != entry._translation )
                    return true;
                if ( entry._translatorComment.empty() == false && entry._translatorComment != pTranslation->_translatorComment )
                    return true;
                const auto sourceIt   = mapSource.find( entry._context );
                const bool bConfirmed = entry._bFuzzy == false && sourceIt != mapSource.end() && sourceIt->second->_source == entry._source;
                return bConfirmed && LocalizationTools::needsConfirmation( translation.computeState( entry._context, sourceIt->second ) );
            }

            /** @brief 명령 인자 @p projectArgument 가 고르는 프로젝트 파일들입니다. 비었으면 기본 대상, `kAllProjects` 면 모든 게임의 프로젝트, 아니면 그 경로 하나입니다. */
            static void collectTargetProjects( string_view projectArgument, vector<string>& outListProjectPath )
            {
                outListProjectPath.clear();
                const bool bAll = projectArgument == LocalizationTools::kAllProjects;
                if ( projectArgument.empty() || bAll )
                    LocalizationTools::collectProjectPaths( outListProjectPath, bAll );
                else
                    outListProjectPath.push_back( string( projectArgument ) );
            }

            /** @brief 1) 해시가 없는 번역은 현재 원문의 번역으로 받고, 현재 번역은 메모리에 쌓고, 원문이 없는 키의 번역은 뺍니다. */
            static void reconcileTranslation( const map<string, const SourceTextEntry*>& mapSource, TranslationTable& inoutTranslation, TranslationMemory& inoutMemory,
                                              LocalizationGatherResult::CultureReport& inoutCultureReport )
            {
                vector<string> listOrphan;
                for ( auto& [key, entry] : inoutTranslation.getMutableEntries() )
                {
                    const auto sourceIt = mapSource.find( key );
                    if ( sourceIt == mapSource.end() )
                    {
                        listOrphan.push_back( key );
                        continue;
                    }
                    if ( entry._sourceHash == 0 )
                    {
                        entry._sourceHash            = SourceTextEntry::computeSourceHash( sourceIt->second->_source );
                        inoutCultureReport._bChanged = SW_TRUE;
                    }
                    if ( inoutTranslation.computeState( key, sourceIt->second ) == TranslationState::Current )
                        (void)inoutMemory.addPair( sourceIt->second->_source, entry._text );
                }
                for ( const string& key : listOrphan )
                {
                    (void)inoutTranslation.removeEntry( key ); // 번역이 없던 고아 키면 false — 할 일이 없다
                    ++inoutCultureReport._orphanCount;
                    inoutCultureReport._bChanged = SW_TRUE;
                }
            }

            /** @brief 2) 없는 번역과 오래된 번역을 메모리로 채웁니다. 같은 원문은 그대로 채우고, 비슷한 원문은 검토 표시를 붙입니다(번역이 없는 항목만). */
            static void prefillFromMemory( const map<string, const SourceTextEntry*>& mapSource, const TranslationMemory& memory, TranslationTable& inoutTranslation,
                                           LocalizationGatherResult::CultureReport& inoutCultureReport )
            {
                for ( const auto& [key, pSource] : mapSource )
                {
                    const TranslationState state = inoutTranslation.computeState( key, pSource );
                    if ( state != TranslationState::Missing && state != TranslationState::Stale )
                        continue;
                    TranslationMemory::Match match;
                    if ( memory.tryGetBestMatch( pSource->_source, match ) == false )
                        continue;
                    if ( match._bExact == false && state == TranslationState::Stale )
                        continue; // 오래된 번역은 이전 문구를 그대로 둔다. 번역가가 PO 에서 이전 원문과 함께 본다
                    TranslationEntry& entry      = inoutTranslation.getOrCreateEntry( key );
                    entry._text                  = match._text;
                    entry._sourceHash            = SourceTextEntry::computeSourceHash( pSource->_source );
                    entry._bReview               = match._bExact == false;
                    inoutCultureReport._bChanged = SW_TRUE;
                    if ( match._bExact )
                        ++inoutCultureReport._prefilledExact;
                    else
                        ++inoutCultureReport._prefilledFuzzy;
                }
            }

            /** @brief 3) 원문 키마다 번역 상태를 세고 번역을 검사합니다. */
            static void countAndValidate( const string& culture, const map<string, const SourceTextEntry*>& mapSource, const TranslationTable& translation,
                                          LocalizationGatherResult::CultureReport& inoutCultureReport, TextGatherReport& inoutReport )
            {
                for ( const auto& [key, pSource] : mapSource )
                {
                    const TranslationEntry* pEntry = translation.findEntry( key );
                    if ( pEntry != nullptr )
                        validateTranslation( culture, key, *pSource, *pEntry, inoutReport );
                    ++inoutCultureReport._arrStateCount[translation.computeState( key, pSource )];
                }
            }

            /**
             * @brief 문화권 번역 테이블 하나를 수집 결과에 맞춥니다. 해시가 없는 번역에 해시를 기록하고, 현재 번역을 번역 메모리에 쌓고, 원문 테이블에 없는 키의 번역을 빼고,
             *        없거나 오래된 번역을 메모리로 미리 채운 뒤 상태를 세고 검사합니다.
             */
            static void updateTranslation( const DiskPath& projectPath, const string& culture, const map<string, const SourceTextEntry*>& mapSource, WriteMode mode,
                                           LocalizationGatherResult& inoutResult )
            {
                LocalizationGatherResult::CultureReport& cultureReport = inoutResult._listCulture.emplace_back();
                cultureReport._culture                                 = culture;
                const DiskPath      path                               = LocalizationProject::makeTranslationPath( projectPath, culture );
                const DiskPath      memoryPath                         = makeMemoryPath( projectPath, culture );
                editor::AssetWriter writer{ editor::AssetWriteBaseline::Captured };
                writer.acceptRead( editor::AssetReadBaseline{ path } );
                writer.acceptRead( editor::AssetReadBaseline{ memoryPath } );
                TranslationTable     translation;
                const expected<void> read = loadTranslation( path, culture, translation );
                if ( read.has_value() == false )
                {
                    inoutResult._report._listIssue.push_back( { path.str(), StringUtil::toString( read.error() ), LogLevel::Error } );
                    return;
                }
                TranslationMemory memory;
                if ( loadMemory( memoryPath, culture, memory, inoutResult._report ) == false )
                    return;
                const string memoryBefore = memory.saveToString();

                reconcileTranslation( mapSource, translation, memory, cultureReport );
                prefillFromMemory( mapSource, memory, translation, cultureReport );
                countAndValidate( culture, mapSource, translation, cultureReport, inoutResult._report );

                const bool bMemoryChanged = memory.saveToString() != memoryBefore;
                if ( cultureReport._bChanged == false && bMemoryChanged == false )
                    return;
                cultureReport._bChanged = SW_TRUE;
                if ( mode == WriteMode::CheckOnly )
                {
                    inoutResult._bOutOfDate = true;
                    return;
                }
                const bool               bHasTranslations = translation.getEntries().empty() == false || FileUtil::exists( path );
                const optional<DiskPath> failedPath       = writeTranslation( writer, path, translation, bHasTranslations, memoryPath, memory, bMemoryChanged );
                if ( failedPath.has_value() )
                    inoutResult._report._listIssue.push_back( { failedPath->str(), "translation table or memory could not be written - neither was changed", LogLevel::Error } );
            }

            /**
             * @brief 번역 표 @p translation(@p bWriteTable 일 때)과 번역 메모리 @p memory(@p bWriteMemory 일 때)를 파일 저널 하나로 씁니다(`EditorFileTransaction::writeFile`).
             * @details 둘 중 하나라도 지면 모두 되돌린다. 표와 메모리 가운데 한쪽만 새것으로 남지 않는다.
             * @param writer 두 파일을 읽기 앞에 기준을 뜬 쓰기 문. 읽은 뒤 밖에서 바뀐 파일은 거절한다
             * @return 못 쓴 파일의 경로입니다(저널을 열거나 끝내지 못했으면 표 경로). 다 썼으면 빈 값입니다.
             */
            [[nodiscard]] static optional<DiskPath> writeTranslation( editor::AssetWriter& writer, const DiskPath& path, const TranslationTable& translation, bool bWriteTable, const DiskPath& memoryPath,
                                                                      const TranslationMemory& memory, bool bWriteMemory )
            {
                if ( bWriteTable == false && bWriteMemory == false )
                    return nullopt;
                editor::EditorFileTransaction transaction{ editor::EditorFileTransaction::getDefaultJournalRoot(), "write translation" };
                if ( transaction.begin() == false )
                    return path;
                optional<DiskPath> failedPath;
                if ( bWriteTable && transaction.writeFile( writer, path, [&]
                { return writer.saveAsset( path, translation ); } ) == false )
                    failedPath = path;
                const bool bWritesMemory = failedPath.has_value() == false && bWriteMemory;
                if ( bWritesMemory && transaction.writeFile( writer, memoryPath, [&]
                { return writer.saveAsset( memoryPath, memory ); } ) == false )
                    failedPath = memoryPath;
                // 되돌리지 못한 것은 `finish` 가 알리고 저널이 남아 다음 기동이 다시 한다.
                if ( transaction.finish( failedPath.has_value() == false ) == editor::EditorFileTransaction::FinishResult::Committed )
                    return nullopt;
                if ( failedPath.has_value() == false )
                    failedPath = optional<DiskPath>{ path };
                return failedPath;
            }

            /** @brief PO 하나를 만듭니다. 원문 테이블의 모든 키를 사전 순으로 담습니다. */
            static PortableObjectFile makePortableObject( const LocalizationProject& project, string_view culture, const map<string, const SourceTextEntry*>& mapSource,
                                                          const TranslationTable& translation, const TranslationMemory& memory, LocalizationExchangeResult& outResult )
            {
                PortableObjectFile file;
                file._language    = string( culture );
                file._projectName = project._name;
                for ( const auto& [key, pSource] : mapSource )
                {
                    PortableObjectFile::Entry& entry = file._listEntry.emplace_back();
                    entry._context                   = key;
                    entry._source                    = pSource->_source;
                    if ( pSource->_context.empty() == false )
                    {
                        StringBuilder<constant::buffer::kMax256> commentBuilder;
                        commentBuilder.appendFormat( "Context: %#", pSource->_context );
                        entry._listExtractedComment.push_back( commentBuilder.toString() );
                    }
                    if ( pSource->_comment.empty() == false )
                        entry._listExtractedComment.push_back( pSource->_comment );
                    if ( pSource->_maxLength != 0 )
                    {
                        StringBuilder<constant::buffer::kMax256> textBuilder;
                        textBuilder.appendFormat( "Max length: %#", pSource->_maxLength );
                        entry._listExtractedComment.push_back( textBuilder.toString() );
                    }
                    for ( const string& origin : pSource->_listOrigin )
                    {
                        entry._listReference.push_back( origin );
                    }
                    ++outResult._entryCount;

                    const TranslationEntry* pTranslation = translation.findEntry( key );
                    if ( pTranslation == nullptr )
                        continue;
                    entry._translation       = pTranslation->_text;
                    entry._translatorComment = pTranslation->_translatorComment;
                    ++outResult._translatedCount;
                    const TranslationState state = translation.computeState( key, pSource );
                    entry._bFuzzy                = LocalizationTools::needsConfirmation( state );
                    outResult._fuzzyCount += entry._bFuzzy ? 1u : 0u;
                    if ( state == TranslationState::Stale )
                    {
                        entry._previousSource = memory.findSourceOfText( pTranslation->_text );
                        ++outResult._staleCount;
                    }
                }
                return file;
            }

            /**
             * @brief 문화권 @p inoutResult._culture 의 PO 를 번역 표 · 메모리에서 만들어 @p inoutResult._path 와 견주고, 다르면 씁니다. CheckOnly 면 쓰지 않고 @p outbDiffers 를 켭니다.
             * @return 번역 표 · 메모리를 못 읽었거나 PO 를 못 썼으면 false 입니다(까닭은 로그).
             */
            [[nodiscard]] static bool writePortableObject( const LocalizationProject& project, const DiskPath& projectPath, const map<string, const SourceTextEntry*>& mapSource,
                                                           WriteMode mode, LocalizationExchangeResult& inoutResult, bool& outbDiffers )
            {
                const string&        culture = inoutResult._culture;
                TranslationTable     translation;
                const expected<void> read = loadTranslation( LocalizationProject::makeTranslationPath( projectPath, culture ), culture, translation );
                if ( read.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "LocalizationTools.ExportPoFailed", "[ExportPo] %#", read.error() );
                    return false;
                }
                // 번역 메모리가 깨졌으면 그 문화권은 내보내지 않는다. 번역 테이블과 같다. 빈 메모리로 내보내면 이전 원문과 제안이 조용히 빠진 PO 가 나간다.
                TranslationMemory memory;
                if ( loadMemoryOrLog( makeMemoryPath( projectPath, culture ), culture, "ExportPo", memory ) == false )
                    return false;
                const string text = makePortableObject( project, culture, mapSource, translation, memory, inoutResult ).toText();
                string       existing;
                if ( FileUtil::readOptionalTextFile( inoutResult._path, existing ) == ReadResult::Read && existing == text )
                    return true;
                if ( mode == WriteMode::CheckOnly )
                {
                    outbDiffers = true;
                    return true;
                }
                editor::AssetWriter            writer{ editor::AssetWriteBaseline::None };
                const editor::AssetWriteResult written = writer.writeText( inoutResult._path, text );
                if ( written == editor::AssetWriteResult::Failed ) // 거절은 문이 이미 알렸다
                    SW_LOG_ERROR_ID( "LocalizationTools.CouldNotWritten", "[ExportPo] '%#' could not be written", inoutResult._path.c_str() );
                return written == editor::AssetWriteResult::Written;
            }

            /** @brief 프로젝트와 원문 테이블들을 읽어 키에서 원문 테이블 행으로의 대응을 만듭니다. */
            [[nodiscard]] static bool loadProjectSources( string_view projectPath, LocalizationProject& outProject, vector<SourceStringTable>& outListTable,
                                                          map<string, const SourceTextEntry*>& outMapSource, DiskPath& outAbsolutePath )
            {
                outAbsolutePath                         = resolveAbsolutePath( projectPath );
                const expected<void> loadFromFileResult = outProject.loadFromFile( outAbsolutePath );
                if ( loadFromFileResult.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "LocalizationTools.LocalizationProjectNotLoaded", "Localization project is not loaded: %#", loadFromFileResult.error() );
                    return false;
                }
                outListTable.assign( outProject._listStringTable.size(), SourceStringTable{} );
                for ( size_t tableIndex = 0; tableIndex < outListTable.size(); ++tableIndex )
                {
                    const DiskPath       tablePath = LocalizationProject::makeSiblingPath( outAbsolutePath, outProject._listStringTable[tableIndex] );
                    const expected<void> read      = outListTable[tableIndex].loadFromFile( tablePath );
                    if ( read.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "LocalizationTools.StringTableNotLoaded", "String table is not loaded: %#", read.error() );
                        return false;
                    }
                }
                collectSourceEntries( outListTable, outMapSource );
                return true;
            }

            /** @brief 원문 테이블들의 키에서 행으로의 대응을 만듭니다. 같은 키가 여러 테이블에 있으면 앞 테이블의 것입니다. */
            static void collectSourceEntries( const vector<SourceStringTable>& listTable, map<string, const SourceTextEntry*>& outMapSource )
            {
                outMapSource.clear();
                for ( const SourceStringTable& table : listTable )
                {
                    for ( const auto& [key, entry] : table.getEntries() )
                    {
                        outMapSource.emplace( key, &entry );
                    }
                }
            }

            /** @brief 수집이 쓰는 원문 테이블들을 읽습니다. 아직 없는 테이블은 원문 문화권의 빈 테이블입니다(첫 수집이 만든다). 읽지 못하면 false 입니다. */
            [[nodiscard]] static bool loadGatherTables( const DiskPath& absoluteProjectPath, const LocalizationProject& project, vector<SourceStringTable>& outListTable )
            {
                outListTable.assign( project._listStringTable.size(), SourceStringTable{} );
                for ( size_t tableIndex = 0; tableIndex < outListTable.size(); ++tableIndex )
                {
                    const DiskPath tablePath = LocalizationProject::makeSiblingPath( absoluteProjectPath, project._listStringTable[tableIndex] );
                    if ( FileUtil::exists( tablePath ) == false )
                    {
                        outListTable[tableIndex].setCulture( project._sourceCulture );
                        continue;
                    }
                    const expected<void> read = outListTable[tableIndex].loadFromFile( tablePath );
                    if ( read.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "LocalizationTools.StringTableNotLoaded", "String table is not loaded: %#", read.error() );
                        return false;
                    }
                }
                return true;
            }

            /**
             * @brief 다른 프로젝트가 맡는, 이 프로젝트 코드 루트 안쪽의 더 깊은 코드 루트입니다(엔진 `Source/Game/Framework` 안의 키트 폴더).
             * @details 소스 파일 하나는 그 파일을 덮는 코드 루트 가운데 가장 깊은 것의 프로젝트에만 든다 — 키트를 더해도 엔진 프로젝트를 고치지 않는다(언리얼 플러그인 타깃이 제 폴더를 모으는 자리).
             */

            static vector<string> collectNestedCodeRoots( string_view projectPath, const LocalizationProject& project )
            {
                if ( project._listCodeRoot.empty() )
                    return {}; // 코드 루트가 없으면 안쪽 루트도 없다 — 모든 팩의 프로젝트를 읽지 않는다
                vector<string> listProjectPath;
                LocalizationTools::collectProjectPaths( listProjectPath, true );
                const ComparableDiskPath selfKey = PathUtil::makeComparableDiskPath( resolveAbsolutePath( projectPath ).str() ); // 프로젝트마다 견주는 고정 쪽은 한 번 접는다
                vector<string>           listNested;
                for ( const string& otherPath : listProjectPath )
                {
                    if ( PathUtil::isSameDiskPath( selfKey, otherPath ) )
                        continue;
                    LocalizationProject other;
                    if ( other.loadFromFile( resolveAbsolutePath( otherPath ) ).has_value() == false )
                        continue; // 그 프로젝트의 수집이 읽기 오류를 알린다
                    for ( const string& otherRoot : other._listCodeRoot )
                    {
                        const string otherPath = PathUtil::normalizeSeparators( otherRoot );
                        for ( const string& ownRoot : project._listCodeRoot )
                        {
                            string_view rest;
                            if ( otherRoot.size() > ownRoot.size() && PathUtil::tryStripFolderPrefix( otherPath, PathUtil::normalizeSeparators( ownRoot ), rest ) )
                                listNested.push_back( otherPath );
                        }
                    }
                }
                return listNested;
            }

            /** @brief 코드 루트 아래의 소스 파일(`kArrCodeExtension`)에서 문구를 모읍니다. 출처는 저장소 기준 상대 경로입니다. @p listNestedRoot 아래 파일은 그 프로젝트의 것이라 건너뜁니다. */
            static void gatherCodeRoots( const LocalizationProject& project, const DiskPath& repositoryRoot, const vector<string>& listNestedRoot, TextGatherer& gatherer )
            {
                for ( const string& codeRoot : project._listCodeRoot )
                {
                    const DiskPath   codeFolder = repositoryRoot.join( codeRoot );
                    vector<DiskPath> listFile;
                    if ( FileUtil::isFolder( codeFolder ) == false || FileUtil::collectFiles( codeFolder, kArrCodeExtension, listFile, ScanDepth::Recursive ) == false )
                    {
                        gatherer.addIssue( codeRoot, "code root does not exist", LogLevel::Error );
                        continue;
                    }
                    VectorUtil::sort( listFile );
                    for ( const DiskPath& filePath : listFile )
                    {
                        // 테스트 소스는 배포 문구가 아니다(배포 빌드도 짓지 않는다). 테스트가 쓰는 키가 엔진 표에 오르지 않게 한다.
                        if ( SourcePathUtil::isTestSourcePath( filePath.str().c_str() ) )
                            continue;
                        string relative;
                        if ( FileUtil::tryMakeRelativePath( repositoryRoot, filePath, relative ) == false )
                            relative = filePath.str();
                        relative           = PathUtil::normalizeSeparators( relative );
                        const bool bNested = ContainerUtil::containsIf( listNestedRoot, [&relative]( const string& nestedRoot )
                        {
                            string_view rest;
                            return PathUtil::tryStripFolderPrefix( relative, nestedRoot, rest );
                        } );
                        if ( bNested )
                            continue;
                        string text;
                        if ( FileUtil::readTextFile( filePath, text ).has_value() == false )
                        {
                            gatherer.addIssue( relative, "file cannot be read", LogLevel::Error );
                            continue;
                        }
                        gatherer.gatherCodeText( text, relative );
                        gatherer.recordScannedFile();
                    }
                }
            }

            /** @brief 에셋 루트 아래의 XML · 대화 파일에서 문구를 모읍니다. 출처는 에셋 id 입니다. */
            static void gatherAssetRoots( const LocalizationProject& project, TextGatherer& gatherer )
            {
                for ( const DataPath& assetRootPath : project._listAssetRoot )
                {
                    const string&    assetRoot   = assetRootPath.get();
                    const DiskPath   assetFolder = resolveAbsolutePath( assetRoot );
                    vector<DiskPath> listFile;
                    // 에셋 루트가 콘텐츠 루트면 옛 작업 도메인 자리의 찌꺼기가 섞인다 — EditorContentScan 이 뺀다
                    const bool bListed = FileUtil::isFolder( assetFolder ) && editor::EditorContentScan::collectFiles( assetFolder, editor::EditorContentScan::kArrDataXMLExtension, listFile, ScanDepth::Recursive );
                    if ( bListed == false )
                    {
                        gatherer.addIssue( assetRoot, "asset root does not exist", LogLevel::Error );
                        continue;
                    }
                    VectorUtil::sort( listFile );
                    for ( const DiskPath& filePath : listFile )
                    {
                        string text; // 대화 그래프(`.dialogue.xml`)도 XML 이다
                        if ( FileUtil::readTextFile( filePath, text ).has_value() == false )
                        {
                            gatherer.addIssue( filePath.str(), "file cannot be read", LogLevel::Error );
                            continue;
                        }
                        LocalizationTools::gatherAssetFile( project, gatherer, text, editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( filePath ) );
                        gatherer.recordScannedFile();
                    }
                }
            }

            /** @brief 결과를 로그로 남깁니다. 사람이 읽는 보고입니다. */
            static void logGatherResult( const LocalizationGatherResult& result )
            {
                const TextGatherReport& report = result._report;
                SW_LOG_INFO_ID( "LocalizationTools.ProjectFilesAddedChanged", "[GatherText] project '%#': %# files, +%# added, ~%# changed, -%# removed, %# unchanged%#", result._projectName.c_str(), result._fileCount,
                                report._listAdded.size(), report._listChanged.size(), report._listRemoved.size(), report._unchangedCount,
                                result._bOutOfDate ? " (OUT OF DATE)" : ( result._bWritten ? " (written)" : "" ) );
                // 줄을 모아 한 번에 쓴다. 정보 로그가 빠지는 배포 구성에서도 같은 코드를 쓴다.
                StringBuilder<constant::buffer::kMax1024> details;
                for ( const string& key : report._listAdded )
                {
                    details.appendFormat( "\n  + %#", key );
                }
                for ( const string& key : report._listChanged )
                {
                    details.appendFormat( "\n  ~ %#", key );
                }
                for ( const string& key : report._listRemoved )
                {
                    details.appendFormat( "\n  - %#", key );
                }
                for ( const LocalizationGatherResult::CultureReport& culture : result._listCulture )
                {
                    details.appendFormat( "\n  %#: %# current, %# stale, %# review, %# missing, %# orphan removed, %# exact + %# fuzzy from translation memory", culture._culture,
                                          culture._arrStateCount[TranslationState::Current], culture._arrStateCount[TranslationState::Stale], culture._arrStateCount[TranslationState::Review], culture._arrStateCount[TranslationState::Missing], culture._orphanCount, culture._prefilledExact,
                                          culture._prefilledFuzzy );
                }
                if ( details.size() > 0 )
                    SW_LOG_INFO_ID( "LocalizationTools.GatherTextDone", "[GatherText] %#%#", result._projectName.c_str(), details.c_str() );
                for ( const TextGatherIssue& issue : report._listIssue )
                {
                    if ( issue._severity == LogLevel::Error )
                        SW_LOG_ERROR_ID( "LocalizationTools.GatherTextIssue", "[GatherText] %#: %#", issue._location.c_str(), issue._message.c_str() );
                    else
                        SW_LOG_WARNING_ID( "LocalizationTools.GatherTextIssue", "[GatherText] %#: %#", issue._location.c_str(), issue._message.c_str() );
                }
            }

            /** @brief 확인 모드의 통과 조건입니다. 테이블이 최신이고, 문제(경고 포함)가 없고, 출시 문화권의 번역이 모두 최신이면 true 입니다. 실패 이유는 오류로 남깁니다. */
            static bool isCheckClean( const LocalizationGatherResult& result )
            {
                bool bClean{ true };
                if ( result._bOutOfDate )
                {
                    SW_LOG_ERROR_ID( "LocalizationTools.ProjectTablesTranslationMemory", "[CheckText] project '%#': tables, translation memory or PO files are out of date - run App --gather-text and commit the result", result._projectName.c_str() );
                    bClean = false;
                }
                if ( result._report._listIssue.empty() == false )
                {
                    SW_LOG_ERROR_ID( "LocalizationTools.ProjectGatherIssueSee", "[CheckText] project '%#': %# gather issue(s) - see the lines above", result._projectName.c_str(), result._report._listIssue.size() );
                    bClean = false;
                }
                for ( const LocalizationGatherResult::CultureReport& culture : result._listCulture )
                {
                    const bool bIncompleteStaged = culture._bStaged && culture.countIncomplete() > 0;
                    if ( bIncompleteStaged == false )
                        continue;
                    SW_LOG_ERROR_ID( "LocalizationTools.ProjectCultureMissingStale", "[CheckText] project '%#' culture '%#': %# missing, %# stale, %# review - translate them (or --export-po / --import-po)", result._projectName.c_str(),
                                     culture._culture.c_str(), culture._arrStateCount[TranslationState::Missing], culture._arrStateCount[TranslationState::Stale], culture._arrStateCount[TranslationState::Review] );
                    bClean = false;
                }
                return bClean;
            }
        };
    } // namespace

    void LocalizationTools::collectProjectPaths( vector<string>& outListProjectPath, bool bAllGames )
    {
        collectProjectsUnder( collectProjectRoots( bAllGames ), outListProjectPath );
    }

    void LocalizationTools::collectProjectsUnder( const vector<DiskPath>& listRoot, vector<string>& outListProjectPath )
    {
        outListProjectPath.clear();
        for ( const DiskPath& root : listRoot )
        {
            // 풀지 못한 프로젝트 파일(빈 경로)도 담는다. 읽는 쪽이 오류로 알린다.
            if ( root.empty() || StringUtil::endsWith( root.str(), LocalizationProject::kExtension, TextCase::IgnoreCase ) )
                outListProjectPath.push_back( root.str() );
            else
                LocalizationToolsInternal::appendFolderProjects( root, outListProjectPath );
        }
    }

    vector<DiskPath> LocalizationTools::collectProjectRoots( bool bAllGames )
    {
        vector<DiskPath> listRoot;
        // 프로젝트 파일이 먼저이고, 그 폴더의 다른 프로젝트가 뒤따른다.
        const auto appendProject = [&listRoot]( const string& projectID )
        {
            const DiskPath project = LocalizationToolsInternal::resolveAbsolutePath( projectID );
            listRoot.push_back( project );
            if ( project.empty() == false )
                listRoot.push_back( project.getParent() );
        };
        const auto appendFolder = [&listRoot]( DiskPath folder )
        {
            if ( folder.empty() == false )
                listRoot.push_back( std::move( folder ) );
        };
        // 에디터 모듈은 엔진 서비스를 서비스 테이블로만 접근한다. EngineSubsystems.h 는 Engine, App, 테스트 전용이다.
        // 엔진 문자열 프로젝트 경로는 데이터에서 읽은 테이블에만 있다 — 테이블이 없으면 대신 쓸 값이 없으므로 오류로 알리고 엔진 프로젝트를 빼고 모은다.
        const EngineDefaultAssets* pDefaultAssets = editor::EditorSubsystem::findSubsystem<const EngineDefaultAssets>();
        if ( pDefaultAssets != nullptr )
            appendProject( pDefaultAssets->_localizationProject.get() );
        else
            SW_LOG_ERROR_ID( "LocalizationTools.EngineDefaultAssetsNot", "Engine default assets are not loaded - the engine localization project is left out" );
        // 에디터 UI 문구 — 에디터가 올린 표를 쓰고, 에디터 범위 없이 도는 명령줄 도구는 표를 직접 읽는다.
        editor::EditorDefaultAssets        loadedAssets;
        const editor::EditorDefaultAssets* pEditorAssets = editor::EditorSubsystem::findSubsystem<const editor::EditorDefaultAssets>();
        if ( pEditorAssets == nullptr && editor::EditorDefaultAssets::load( loadedAssets ) )
            pEditorAssets = &loadedAssets;
        if ( pEditorAssets != nullptr )
            appendProject( pEditorAssets->_localizationProject.get() ); // 그 폴더에 에디터 플러그인(`plugins/<플러그인>/`)도 있다
        else
            SW_LOG_ERROR_ID( "LocalizationTools.EditorDefaultAssetsNot", "Editor default assets are not loaded - the editor localization project is left out" );

        const string localizationFolder{ constant::path::kLocalizationFolder }; // 팩 뿌리의 형식 폴더다(엔진 팩의 `engine/localization` 과 같은 자리)
        // 키트 프로젝트(`common/localization/kits/<키트>/`)는 키트 모듈이 실행 중에 올린다(`LocalizationModuleProject`) — 활성 게임이 공용 팩에 기대지 않아도 모은다.
        appendFolder( editor::EditorPaths::findContentFolder( PathUtil::joinPath( constant::path::kCommonPack, localizationFolder ) ) );
        if ( bAllGames )
        {
            for ( const string& packDomain : AssetPaths::collectProjectDomains( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath() ) )
            {
                appendFolder( editor::EditorPaths::findContentFolder( PathUtil::joinPath( packDomain, localizationFolder ) ) );
            }
        }
        else
        {
            for ( DiskPath& gameFolder : editor::EditorPaths::collectGamePackFolders( localizationFolder ) ) // 활성 게임이 싣는 팩마다(게임 팩 + 의존 팩)
            {
                appendFolder( std::move( gameFolder ) );
            }
        }
        return listRoot;
    }

    void LocalizationTools::gatherAssetFile( const LocalizationProject& project, TextGatherer& gatherer, string_view fileText, string_view origin )
    {
        if ( StringUtil::endsWith( origin, DialogueGraphAsset::kExtension, TextCase::IgnoreCase ) )
        {
            DialogueGraphAsset dialogue;
            if ( dialogue.loadFromDetachedText( fileText ) == false )
            {
                gatherer.addIssue( origin, "dialogue cannot be parsed", LogLevel::Error );
                return;
            }
            // 화자 이름(화자 목록) · 증거 · 대사 · 선택지 — 키이거나 글 그대로인 값을 넣는다(대화 그래프가 같은 규칙으로 찾는다)
            for ( const DialogueSpeaker& speaker : dialogue._listSpeaker )
            {
                gatherer.addTextOrKey( speaker._name, "Dialogue speaker name", origin );
            }
            for ( const DialogueRecordItem& evidence : dialogue._listEvidence )
            {
                gatherer.addTextOrKey( evidence._name, "Dialogue evidence name", origin );
                for ( const string& description : evidence._listDescription )
                {
                    gatherer.addTextOrKey( description, "Dialogue evidence description", origin );
                }
            }
            for ( const DialogueAssetNode& node : dialogue._listNode )
            {
                if ( node._text.empty() == false )
                    gatherer.addTextOrKey( node._text, "Dialogue line", origin );
                if ( node._shout.empty() == false )
                    gatherer.addTextOrKey( node._shout, "Dialogue shout", origin );
                for ( const string& choice : node._listChoice )
                {
                    if ( choice.empty() == false )
                        gatherer.addTextOrKey( choice, "Dialogue choice", origin );
                }
            }
            return;
        }
        if ( StringUtil::endsWith( origin, ".xml", TextCase::IgnoreCase ) == false )
            return;

        XMLDocument document; // 규칙 · 카탈로그 글 추정 · 리플렉션 훑기가 한 번 푼 문서를 함께 본다
        if ( document.parse( fileText, origin ) == false )
        {
            fixed_string<constant::buffer::kMax512> issueText;
            formatstring( issueText, "XML cannot be parsed: %#", document.getLastError() );
            gatherer.addIssue( origin, issueText, LogLevel::Error );
            return;
        }
        const XMLNode root = document.getRoot();
        if ( root.isValid() == false )
            return;
        for ( const LocalizationAssetRule& rule : project._listAssetRule )
        {
            if ( StringUtil::endsWith( origin, rule._fileSuffix, TextCase::IgnoreCase ) )
                LocalizationToolsInternal::applyAssetRule( rule, root, gatherer, origin, 0 );
        }
        LocalizationToolsInternal::reportMissingRuleText( project, root, gatherer, origin );
        gatherer.gatherReflectedXML( root, origin );
    }

    bool LocalizationTools::gatherProject( string_view projectPath, const DiskPath& repositoryRoot, WriteMode mode, LocalizationGatherResult& outResult )
    {
        using Internal                = LocalizationToolsInternal;
        outResult                     = LocalizationGatherResult{};
        const DiskPath       absolute = Internal::resolveAbsolutePath( projectPath );
        LocalizationProject  project;
        const expected<void> loadFromFileResult = project.loadFromFile( absolute );
        if ( loadFromFileResult.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationTools.LocalizationProjectNotLoaded", "Localization project is not loaded: %#", loadFromFileResult.error() );
            return false;
        }
        outResult._projectName = project._name;
        if ( mode == WriteMode::Apply && validatePoImported( projectPath, {} ) == false )
            return false;

        outResult._gatherTablePath = LocalizationProject::makeSiblingPath( absolute, project._listStringTable.front() ); // 빈 목록은 프로젝트 읽기가 거절한다
        editor::AssetWriter writer{ editor::AssetWriteBaseline::Captured };
        writer.acceptRead( editor::AssetReadBaseline{ outResult._gatherTablePath } ); // 표를 읽기 앞이다 — 코드 훑기가 도는 동안 밖에서 고친 표를 덮지 않는다
        vector<SourceStringTable> listTable;
        if ( Internal::loadGatherTables( absolute, project, listTable ) == false )
            return false;
        SourceStringTable&               gatherTable = listTable.front();
        vector<const SourceStringTable*> listOtherTable;
        for ( size_t tableIndex = 1; tableIndex < listTable.size(); ++tableIndex )
        {
            listOtherTable.push_back( &listTable[tableIndex] );
        }
        // 의존 프로젝트(키트 → 엔진)의 원문 표는 참조로만 본다 — 키를 빌려 쓰는 쪽이 같은 글을 다시 모으지 않는다.
        vector<vector<SourceStringTable>> listDependencyTable( project._listDependency.size() );
        for ( size_t dependencyIndex = 0; dependencyIndex < project._listDependency.size(); ++dependencyIndex )
        {
            const DiskPath       dependencyPath = Internal::resolveAbsolutePath( project._listDependency[dependencyIndex].get() );
            LocalizationProject  dependency;
            const expected<void> read = dependency.loadFromFile( dependencyPath );
            if ( read.has_value() == false )
            {
                SW_LOG_ERROR_ID( "LocalizationTools.DependencyProjectNotLoaded", "Localization project '%#' depends on '%#', which is not loaded: %#", project._name,
                                 project._listDependency[dependencyIndex].get(), read.error() );
                return false;
            }
            if ( Internal::loadGatherTables( dependencyPath, dependency, listDependencyTable[dependencyIndex] ) == false )
                return false;
            project._listAssetRule.insert( project._listAssetRule.end(), dependency._listAssetRule.begin(), dependency._listAssetRule.end() ); // 같은 형식의 카탈로그를 모으는 규칙은 기대는 프로젝트의 줄 하나다
        }
        for ( const vector<SourceStringTable>& listDependency : listDependencyTable )
        {
            for ( const SourceStringTable& table : listDependency )
            {
                listOtherTable.push_back( &table );
            }
        }

        // 1) 코드 2) 데이터
        TextGatherer gatherer;
        Internal::gatherCodeRoots( project, repositoryRoot, Internal::collectNestedCodeRoots( projectPath, project ), gatherer );
        Internal::gatherAssetRoots( project, gatherer );
        outResult._fileCount = gatherer.getFileCount();

        // 3) 합치기와 쓰기
        outResult._report    = gatherer.mergeInto( gatherTable, listOtherTable );
        const string newText = gatherTable.saveToString();
        string       diskText;
        const bool   bSameOnDisk = FileUtil::readOptionalTextFile( outResult._gatherTablePath, diskText ) == ReadResult::Read && StringUtil::replace( diskText, "\r", "" ) == newText;
        if ( bSameOnDisk == false )
        {
            if ( mode == WriteMode::Apply )
            {
                outResult._bWritten = writer.saveAsset( outResult._gatherTablePath, gatherTable ) == editor::AssetWriteResult::Written;
                // 쓰지 못한 원문 표는 수집 오류다 — 보고에 없으면 `--gather-text` 가 종료 코드 0 으로 끝나 낡은 표가 남은 줄 모른다(번역 표 쓰기와 같은 규칙).
                if ( outResult._bWritten == false )
                    outResult._report._listIssue.push_back( { outResult._gatherTablePath.str(), "source string table could not be written", LogLevel::Error } );
            }
            else
            {
                outResult._bOutOfDate = true;
            }
        }

        // 4) 번역 테이블. 해시 기록, 상태, 검사를 한다
        map<string, const SourceTextEntry*> mapSource;
        Internal::collectSourceEntries( listTable, mapSource );
        for ( const string& culture : project._listCulture )
        {
            Internal::updateTranslation( absolute, culture, mapSource, mode, outResult );
            outResult._listCulture.back()._bStaged = VectorUtil::contains( project._listStagedCulture, CultureTable::normalizeCode( culture ) );
        }

        // 5) PO. 표만 새것이면 PO 의 출처 · 원문이 뒤처진다
        bool bPoDiffers{ false };
        if ( refreshProjectPo( projectPath, {}, mode, bPoDiffers ) == false )
            outResult._report._listIssue.push_back( { absolute.str(), "PO 를 다시 쓰지 못했다(까닭은 위 로그)", LogLevel::Error } );
        outResult._bOutOfDate = outResult._bOutOfDate || bPoDiffers;
        return true;
    }

    bool LocalizationTools::runGatherCommand( WriteMode mode, string_view projectArgument )
    {
        vector<string> listProjectPath;
        LocalizationToolsInternal::collectTargetProjects( projectArgument, listProjectPath );
        if ( listProjectPath.empty() )
        {
            SW_LOG_ERROR_ID( "LocalizationTools.NoLocalizationProjectGather", "[GatherText] no localization project to gather" );
            return false;
        }

        const DiskPath repositoryRoot = ProcessRoots::get()._project;
        bool           bSucceeded{ true };
        for ( const string& projectPath : listProjectPath )
        {
            LocalizationGatherResult result;
            if ( gatherProject( projectPath, repositoryRoot, mode, result ) == false )
            {
                bSucceeded = false;
                continue;
            }
            LocalizationToolsInternal::logGatherResult( result );
            // 검사를 앞 결과와 잇기 전에 돌린다 — 앞 프로젝트가 져도 뒤 프로젝트의 오류가 모두 남아야 한 번에 고친다.
            const bool bProjectClean = result._report.hasErrors() == false && ( mode == WriteMode::Apply || LocalizationToolsInternal::isCheckClean( result ) );
            bSucceeded               = bSucceeded && bProjectClean;
        }
        return bSucceeded;
    }

    bool LocalizationTools::exportProjectPo( string_view projectPath, vector<LocalizationExchangeResult>& outListResult )
    {
        outListResult.clear();
        if ( validatePoImported( projectPath, {} ) == false )
            return false;
        LocalizationProject                 project;
        vector<SourceStringTable>           listTable;
        map<string, const SourceTextEntry*> mapSource;
        DiskPath                            absolute;
        if ( LocalizationToolsInternal::loadProjectSources( projectPath, project, listTable, mapSource, absolute ) == false )
            return false;

        bool bAllWritten{ true };
        bool bDiffers{ false }; // Apply 는 쓰므로 켜지지 않는다
        for ( const string& culture : project._listCulture )
        {
            LocalizationExchangeResult& result = outListResult.emplace_back();
            result._culture                    = culture;
            result._path                       = makePortableObjectPath( absolute, culture );
            bAllWritten                        = LocalizationToolsInternal::writePortableObject( project, absolute, mapSource, WriteMode::Apply, result, bDiffers ) && bAllWritten;
        }
        return bAllWritten;
    }

    DiskPath LocalizationTools::makePortableObjectPath( const DiskPath& projectPath, string_view culture )
    {
        StringBuilder<constant::buffer::kMax256> fileNameBuilder;
        fileNameBuilder.appendFormat( "%#/%#%#", PortableObjectFile::kFolderName, culture, PortableObjectFile::kExtension );
        return LocalizationProject::makeSiblingPath( projectPath, fileNameBuilder.view() );
    }

    bool LocalizationTools::validatePoImported( string_view projectPath, string_view culture )
    {
        using Internal                = LocalizationToolsInternal;
        DiskPath             absolute = Internal::resolveAbsolutePath( projectPath );
        LocalizationProject  project;
        const expected<void> projectRead = project.loadFromFile( absolute );
        if ( projectRead.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationTools.LocalizationProjectNotLoaded", "Localization project is not loaded: %#", projectRead.error() );
            return false;
        }
        vector<string> listCulture;
        for ( const string& projectCulture : project._listCulture )
        {
            const bool bChosen = culture.empty() || culture == projectCulture;
            if ( bChosen && FileUtil::exists( makePortableObjectPath( absolute, projectCulture ) ) )
                listCulture.push_back( projectCulture );
        }
        if ( listCulture.empty() )
            return true; // 원문 표가 아직 없는 첫 수집도 여기서 나간다

        vector<SourceStringTable>           listTable;
        map<string, const SourceTextEntry*> mapSource;
        if ( Internal::loadProjectSources( projectPath, project, listTable, mapSource, absolute ) == false )
            return false;
        bool bAllImported{ true };
        for ( const string& projectCulture : listCulture )
        {
            const DiskPath     poPath = makePortableObjectPath( absolute, projectCulture );
            PortableObjectFile file;
            if ( Internal::readPortableObject( poPath, file ) == false )
                return false; // 풀 수 없는 PO 도 덮지 않는다
            TranslationTable     translation;
            const expected<void> read = Internal::loadTranslation( LocalizationProject::makeTranslationPath( absolute, projectCulture ), projectCulture, translation );
            if ( read.has_value() == false )
            {
                SW_LOG_ERROR_ID( "LocalizationTools.TranslationNotLoaded", "Translation table is not loaded: %#", read.error() );
                return false;
            }
            uint32                           editCount{ 0 };
            const PortableObjectFile::Entry* pFirstEdit{ nullptr };
            for ( const PortableObjectFile::Entry& entry : file._listEntry )
            {
                if ( Internal::isPoOnlyEdit( entry, mapSource, translation ) == false )
                    continue;
                pFirstEdit = pFirstEdit != nullptr ? pFirstEdit : &entry;
                ++editCount;
            }
            if ( pFirstEdit == nullptr )
                continue;
            SW_LOG_ERROR_ID( "LocalizationTools.PoNotImported",
                             "'%#' 에 번역 표로 들이지 않은 편집이 %# 줄 있다(첫 키 '%#') - 다시 쓰면 사라지므로 아무것도 쓰지 않는다. PO 를 고쳤으면 App --import-po=<이 파일> 로 먼저 들이고, 표를 손으로 고쳤으면 py -3 -m Scripts rewrite-localization 으로 PO 를 맞춘다",
                             poPath.str(), editCount, pFirstEdit->_context );
            bAllImported = false;
        }
        return bAllImported;
    }

    bool LocalizationTools::refreshProjectPo( string_view projectPath, string_view culture, WriteMode mode, bool& outbDiffers )
    {
        outbDiffers = false;
        LocalizationProject                 project;
        vector<SourceStringTable>           listTable;
        map<string, const SourceTextEntry*> mapSource;
        DiskPath                            absolute;
        if ( LocalizationToolsInternal::loadProjectSources( projectPath, project, listTable, mapSource, absolute ) == false )
            return false;

        bool bAllWritten{ true };
        for ( const string& projectCulture : project._listCulture )
        {
            LocalizationExchangeResult result;
            result._culture    = projectCulture;
            result._path       = makePortableObjectPath( absolute, projectCulture );
            const bool bChosen = culture.empty() || culture == projectCulture;
            if ( bChosen == false || FileUtil::exists( result._path ) == false )
                continue; // PO 를 새로 만드는 것은 `--export-po` 뿐이다
            bAllWritten = LocalizationToolsInternal::writePortableObject( project, absolute, mapSource, mode, result, outbDiffers ) && bAllWritten;
        }
        return bAllWritten;
    }

    bool LocalizationTools::importPo( string_view projectPath, const DiskPath& poPath, LocalizationExchangeResult& outResult )
    {
        outResult       = LocalizationExchangeResult{};
        outResult._path = poPath;
        LocalizationProject                 project;
        vector<SourceStringTable>           listTable;
        map<string, const SourceTextEntry*> mapSource;
        DiskPath                            absolute;
        if ( LocalizationToolsInternal::loadProjectSources( projectPath, project, listTable, mapSource, absolute ) == false )
            return false;

        PortableObjectFile file;
        if ( LocalizationToolsInternal::readPortableObject( poPath, file ) == false )
            return false;
        const string culture = CultureTable::normalizeCode( file._language );
        if ( VectorUtil::contains( project._listCulture, culture ) == false )
        {
            SW_LOG_ERROR_ID( "LocalizationTools.CultureWhichProjectDoes", "[ImportPo] '%#' is for culture '%#', which project '%#' does not list", poPath.str(), culture.c_str(), project._name.c_str() );
            return false;
        }
        if ( file._projectName.empty() == false && file._projectName != project._name )
        {
            SW_LOG_ERROR_ID( "LocalizationTools.ExportedProjectNot", "[ImportPo] '%#' was exported from project '%#', not '%#'", poPath.str(), file._projectName.c_str(), project._name.c_str() );
            return false;
        }
        outResult._culture = culture;
        // 프로젝트의 PO 가 아닌 파일을 들이면 끝에 프로젝트의 PO 를 덮는다. 같은 파일인지는 글로 본다 — 인자 경로는 상대 경로일 수 있다.
        string     importedText;
        string     projectText;
        const bool bProjectPo = FileUtil::readOptionalTextFile( poPath, importedText ) == ReadResult::Read &&
                                FileUtil::readOptionalTextFile( makePortableObjectPath( absolute, culture ), projectText ) == ReadResult::Read && importedText == projectText;
        if ( bProjectPo == false && validatePoImported( projectPath, culture ) == false )
            return false;

        const DiskPath      translationPath = LocalizationProject::makeTranslationPath( absolute, culture );
        const DiskPath      memoryPath      = LocalizationToolsInternal::makeMemoryPath( absolute, culture );
        editor::AssetWriter writer{ editor::AssetWriteBaseline::Captured };
        writer.acceptRead( editor::AssetReadBaseline{ translationPath } );
        writer.acceptRead( editor::AssetReadBaseline{ memoryPath } );
        TranslationTable     translation;
        const expected<void> read = LocalizationToolsInternal::loadTranslation( translationPath, culture, translation );
        if ( read.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationTools.ImportPoFailed", "[ImportPo] %#", read.error() );
            return false;
        }
        TranslationMemory memory;
        if ( LocalizationToolsInternal::loadMemoryOrLog( memoryPath, culture, "ImportPo", memory ) == false )
            return false;

        for ( const PortableObjectFile::Entry& poEntry : file._listEntry )
        {
            ++outResult._entryCount;
            const auto sourceIt = mapSource.find( poEntry._context );
            if ( poEntry._context.empty() || sourceIt == mapSource.end() )
            {
                SW_LOG_WARNING_ID( "LocalizationTools.KeyNotStringTables", "[ImportPo] key '%#' is not in the string tables - skipped", poEntry._context.c_str() );
                ++outResult._unknownKeyCount;
                continue;
            }
            if ( poEntry._translation.empty() )
                continue; // 번역하지 않은 항목이다. 있던 번역은 그대로 둔다
            TranslationEntry& entry  = translation.getOrCreateEntry( poEntry._context );
            entry._text              = poEntry._translation;
            entry._translatorComment = poEntry._translatorComment;
            entry._sourceHash        = SourceTextEntry::computeSourceHash( poEntry._source ); // 번역가가 본 원문
            entry._bReview           = poEntry._bFuzzy;
            ++outResult._translatedCount;
            outResult._fuzzyCount += poEntry._bFuzzy ? 1u : 0u;
            const bool bStale = poEntry._source != sourceIt->second->_source;
            outResult._staleCount += bStale ? 1u : 0u;
            if ( bStale == false && poEntry._bFuzzy == false )
                (void)memory.addPair( poEntry._source, poEntry._translation );
        }
        // 쓰지 못한 이유(거절 · 쓰기 실패)는 쓰기 문과 저널이 이미 알렸다.
        if ( LocalizationToolsInternal::writeTranslation( writer, translationPath, translation, true, memoryPath, memory, true ).has_value() )
            return false;
        // 들인 문화권만 다시 쓴다 — 아직 들이지 않은 다른 문화권 PO 의 번역을 덮지 않는다.
        bool bDiffers{ false };
        return refreshProjectPo( projectPath, culture, WriteMode::Apply, bDiffers );
    }

    bool LocalizationTools::runExportCommand( string_view projectArgument )
    {
        vector<string> listProjectPath;
        LocalizationToolsInternal::collectTargetProjects( projectArgument, listProjectPath );
        bool bSucceeded = listProjectPath.empty() == false;
        for ( const string& projectPath : listProjectPath )
        {
            vector<LocalizationExchangeResult> listResult;
            bSucceeded = exportProjectPo( projectPath, listResult ) && bSucceeded;
            string summary;
            for ( const LocalizationExchangeResult& result : listResult )
            {
                summary.append( "\n  " ).append( result._culture ).append( " -> " ).append( result._path.str() ).append( ": " ).append( to_string( result._entryCount ) );
                summary.append( " entries, " ).append( to_string( result._translatedCount ) ).append( " translated, " ).append( to_string( result._fuzzyCount ) );
                summary.append( " fuzzy (" ).append( to_string( result._staleCount ) ).append( " stale)" );
            }
            SW_LOG_INFO_ID( "LocalizationTools.ExportPoDone", "[ExportPo] %#%#", projectPath.c_str(), summary.c_str() );
        }
        return bSucceeded;
    }

    bool LocalizationTools::runImportCommand( const DiskPath& poPath, string_view projectArgument )
    {
        string projectPath( projectArgument );
        if ( projectPath.empty() )
        {
            // PO 헤더의 프로젝트 이름으로 기본 대상 중에서 고른다.
            PortableObjectFile file;
            if ( LocalizationToolsInternal::readPortableObject( poPath, file ) == false )
                return false;
            vector<string> listProjectPath;
            collectProjectPaths( listProjectPath, true );
            for ( const string& candidate : listProjectPath )
            {
                LocalizationProject project;
                if ( project.loadFromFile( FileUtil::toDiskPath( candidate ) ).has_value() && project._name == file._projectName )
                    projectPath = candidate;
            }
            if ( projectPath.empty() )
            {
                SW_LOG_ERROR_ID( "LocalizationTools.NoProjectNamedPass", "[ImportPo] no project named '%#' - pass -loc-project=<project file>", file._projectName.c_str() );
                return false;
            }
        }
        LocalizationExchangeResult result;
        if ( importPo( projectPath, poPath, result ) == false )
            return false;
        SW_LOG_INFO_ID( "LocalizationTools.EntriesTranslationsImportedFuzzy", "[ImportPo] %# <- %#: %# entries, %# translations imported, %# fuzzy, %# for an older source, %# unknown keys", result._culture.c_str(), poPath.str(),
                        result._entryCount, result._translatedCount, result._fuzzyCount, result._staleCount, result._unknownKeyCount );
        return true;
    }
} // namespace sw
