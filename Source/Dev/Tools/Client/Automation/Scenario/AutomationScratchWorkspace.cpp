#include "pch.h"

#include "Dev/Tools/Client/Automation/Scenario/AutomationScratchWorkspace.h"

#include "Core/Base/StdHeaders.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationScratch.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{

    namespace
    {
        struct AutomationScratchWorkspaceInternal
        {
            /**
             * @brief 자동화 실행이 쓰면 안 되는 추적 폴더(프로젝트 루트 기준)입니다 — `docs/` 와 `Config/`.
             * @details 언리얼 · 유니티의 자동화 실행도 소스 관리 아래 폴더(`Config/` · `ProjectSettings/`)는 쓰기를 막고 `Saved/` · 임시 폴더로 보낸다. 같은 이유로 둔다.
             */
            static constexpr string_view kTrackedFolders[] = { "docs", "Config" };
            /**
             * @brief `kTrackedFolders` 안에서 쓰기를 허락하는 하위 폴더입니다(프로젝트 루트 기준). 에디터 설정을 저장하는 길이 쓰는 `Config/Editor/` 하나다.
             * @details 프로젝트 설정 창(`Config/Game` · `Config/Engine`)의 저장은 허락하지 않는다 — 시나리오가 그 파일을 고치려면 사본으로 돌려야 한다.
             */
            static constexpr string_view kAllowedConfigWrites[] = { "Config/Editor" };

            /** @brief 사본 폴더의 디스크 자리입니다 — 실행 뿌리 아래(`AssetPaths::getScratchFolderPath`)라 콘텐츠가 아니다. id 가 아니면 빈 경로입니다. */
            static AbsolutePath makeScratchPath( const AutomationScratchFolder& folder )
            {
                const string id = AssetPaths::normalizeAssetID( folder._scratchID );
                return id.empty() ? AbsolutePath{} : AssetPaths::getScratchFolderPath().getParent().join( id );
            }

            /** @brief 사본 파일 하나의 정체성입니다. */
            struct CopiedIdentity
            {
                AssetGUID _guid;
                string    _assetID;
            };

            /**
             * @brief 원본 파일들의 GUID 마다 사본의 GUID 를 정해 @p outMapGUID(원본 → 사본) · @p outListIdentity(사본 → 사본 id)에 담습니다.
             * @details 사본 GUID 는 원본 GUID 와 사본 폴더 id 에서 난다(`AssetGUID::fromName`). 원본 `.meta` 의 산출물 표 줄도 같은 규칙으로 바꾼다 — 사본 `.meta` 의 글을 이 표로
             *          다시 쓰므로(`rebaseIdentities`) 사본 산출물을 디스크에서 읽을 때(`readIdentity`)와 같은 GUID 이고, 산출물이 사본 폴더에 없어도 원본 산출물과 GUID 가 겹치지 않는다.
             */
            static void collectIdentities( const AssetIdentityRules& rules, const AbsolutePath& sourceDir, const vector<AbsolutePath>& listSourceFile, const AutomationScratchFolder& folder,
                                           unordered_map<AssetGUID, AssetGUID>& outMapGUID, vector<CopiedIdentity>& outListIdentity )
            {
                for ( const AbsolutePath& sourceFile : listSourceFile )
                {
                    string relative;
                    if ( FileUtil::makeRelativePath( sourceDir, sourceFile, relative ) == false )
                        continue; // 복사가 그 파일에서 오류로 멈춘다
                    const string              sourceID = PathText::joinPath( folder._sourceID, PathText::normalizeSeparators( relative ) );
                    const optional<AssetGUID> guid     = rules.readIdentity( sourceFile, sourceID );
                    if ( guid.has_value() == false )
                        continue;
                    const AssetGUID copy = AssetGUID::fromName( *guid, folder._scratchID );
                    outMapGUID.insert_or_assign( *guid, copy );
                    // 원본이면 그 `.meta` 의 산출물 표 줄도 — 사본 `.meta` 를 다시 쓰는 표에 든다(산출물 사본은 디스크에서 이 줄을 읽는다).
                    string    metaText;
                    AssetMeta meta;
                    if ( rules.classify( sourceID ) == AssetIdentityKind::Source && FileUtil::readTextFile( AssetMeta::makePath( sourceFile ), metaText ).has_value() &&
                         meta.parseXML( metaText, AssetMeta::makePath( sourceID ) ).has_value() )
                    {
                        for ( const AssetImportOutput& output : meta._listOutput )
                        {
                            const optional<AssetGUID> outputGUID = AssetGUID::tryParse( output._guid );
                            if ( outputGUID.has_value() )
                                outMapGUID.insert_or_assign( *outputGUID, AssetGUID::fromName( *outputGUID, folder._scratchID ) );
                        }
                    }
                    outListIdentity.push_back( CopiedIdentity{ copy, PathText::joinPath( folder._scratchID, PathText::normalizeSeparators( relative ) ) } );
                }
            }

            /** @brief `FileWritePolicy::RuleSignature` — 콘텐츠 루트 · 원본 뿌리 아래 쓰기(사본은 실행 뿌리 아래라 루트 밖이다)와 프로젝트의 `docs/` · `Config/`(허용 목록 밖) 쓰기를 거절합니다. 그 밖(Saved · 임시 폴더)은 시나리오의 몫이라 막지 않는다. */
            static expected<void> allowWrite( string_view path )
            {
                // 지킬 원본(`Content`)이 없는 구성(패키지 - 팩만)에는 막을 것이 없다.
                const AbsolutePath rootPath = ProcessRoots::get()._content;
                if ( FileUtil::isFolder( rootPath ) == false )
                    return {};
                // 상대 경로는 어디를 가리키는지 정할 수 없다 - 통과시키지 않는다(예전에는 절대로 바꾸지 못하면 열어 줬다).
                if ( AbsolutePath::isStrictAbsolute( path ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the path is not absolute - a scenario writes under {out} or a <Scratch> folder" } );
                // `..` 는 풀지 않은 글로 사본 폴더를 벗어난다(`scratch/../engine/…`) — 포함 판정은 글 연산이라 받지 않는다.
                StringBuilder<constant::buffer::kMax1024> wrapped;
                wrapped.appendFormat( "/%#/", PathText::normalizeSeparators( path ) );
                if ( wrapped.view().find( "/../" ) != string_view::npos )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the path has a '..' segment - a scenario writes to a resolved path", path } );
                // 포함 판정은 OS 대소문자 규칙이다(`isPathUnderRoot`). 사본(작업 도메인)은 실행 뿌리 아래라 콘텐츠 루트 밖이다 — 아래 "루트 밖은 연다" 가 연다.
                // 글만 보면 사본 · Saved 안 링크(아직 없는 파일의 조상 포함)가 원본을 가리켜도 연다. 대상과 지킬 뿌리를 링크를 푼 자리로도 본다.
                const optional<AbsolutePath> targetPath = AbsolutePath::tryMake( path );
                const optional<AbsolutePath> realTarget = targetPath.has_value() ? FileUtil::resolveRealPath( *targetPath ) : nullopt;
                if ( realTarget.has_value() == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the path's real location cannot be resolved (a dangling link on the way) - a scenario writes to a resolved path", path } );
                const auto reachesFolder = [&targetPath]( const AbsolutePath& folder, RootInclusion inclusion )
                { return FileUtil::isPathOrTargetUnderFolder( folder, *targetPath, inclusion ); };
                const AbsolutePath projectRoot = ProcessRoots::get()._project;

                // 프로젝트 루트의 추적 폴더 — 허용 목록에 든 하위 폴더만 연다(글과 푼 자리가 모두 그 안이어야 한다).
                for ( const string_view folder : kTrackedFolders )
                {
                    if ( reachesFolder( projectRoot.join( folder ), RootInclusion::IncludeRoot ) == false )
                        continue;
                    const bool bAllowed = std::any_of( std::begin( kAllowedConfigWrites ), std::end( kAllowedConfigWrites ), [&]( string_view allowed )
                    {
                        const AbsolutePath allowedPath = projectRoot.join( allowed );
                        const AbsolutePath realAllowed = FileUtil::resolveRealPath( allowedPath ).value_or( allowedPath );
                        return PathText::isPathUnderRoot( allowedPath.str(), path, RootInclusion::IncludeRoot ) &&
                               PathText::isPathUnderRoot( realAllowed.str(), realTarget->str(), RootInclusion::IncludeRoot );
                    } );
                    if ( bAllowed )
                        return {};
                    return unexpected( Error{ ErrorKind::Unsupported, "an automation run may not write this tracked folder (only Config/Editor is open); run on a <Scratch> copy or write under Saved/", folder } );
                }

                // 추적하는 원본은 사람이 적는 뿌리와 임포트 원본 뿌리(`Content_Raw/`, `raw/…`) 둘이다. 파생 뿌리(`Derived/Imported/`)는 커밋하지 않는 산출물이라 임포트가 쓴다.
                const AbsolutePath sourceRoot = AssetPaths::joinContentPath( rootPath, AssetPaths::kImportSourceDomain );
                if ( reachesFolder( rootPath, RootInclusion::ExcludeRoot ) == false && reachesFolder( sourceRoot, RootInclusion::ExcludeRoot ) == false )
                    return {};
                // 폴더 이름 판정용 글(OS 규칙으로 접었다) — 글과 푼 자리가 모두 골든 폴더여야 한다(골든 폴더 안 링크로 다른 원본에 쓰지 않게).
                const string target     = PathText::makeComparableDiskPath( path ).str();
                const string realFolded = PathText::makeComparableDiskPath( realTarget->str() ).str();
                // 골든 기록 실행(`-scenario-update-golden` · `-scenario-record-missing-golden`)만 시나리오 옆 `golden/`(자동화 폴더 아래 어느 깊이든 — `engine/automation/editor/golden/`)에 쓴다.
                // 그 실행이 하는 일이 바로 그것이고, 쓴 파일은 보고에 남아 리뷰한다. 무엇을 덮을지는 판정(`AutomationGoldenUtil::decide`)이 가른다. 폴더 이름은 판정이 쓰는 것과 같은 상수다.
                bool bUpdateGolden        = false;
                bool bRecordMissingGolden = false;
                if ( engine::isEveryEngineSubsystemBound() )
                {
                    const CommandLine& commandLine = engine::getSubsystem<CommandLine>();
                    (void)commandLine.getArgument( CommandLineArgument::SCENARIO_UPDATE_GOLDEN, bUpdateGolden );
                    (void)commandLine.getArgument( CommandLineArgument::SCENARIO_RECORD_MISSING_GOLDEN, bRecordMissingGolden );
                }
                const auto isGoldenFile = []( string_view folded )
                { return PathText::getFileNamePart( PathText::getFolderPart( folded ) ) == kAutomationGoldenFolder && folded.find( "/automation/" ) != string_view::npos; };
                if ( ( bUpdateGolden || bRecordMissingGolden ) && isGoldenFile( target ) && isGoldenFile( realFolded ) )
                    return {};
                return unexpected( Error{ ErrorKind::Unsupported, "an automation run may write under Resource only inside this folder (declare <Scratch>); this path is a tracked original", AutomationScratch::kScratchDomain } );
            }
        };
    } // namespace

    bool AutomationScratchWorkspace::discard( const AutomationScratchFolder& folder )
    {
        const AbsolutePath scratchDir = AutomationScratchWorkspaceInternal::makeScratchPath( folder );
        return scratchDir.empty() == false && FileUtil::removeFolder( scratchDir ).has_value(); // 못 지우면 FileUtil 이 경로와 이유를 남긴다
    }

    expected<void> AutomationScratchWorkspace::prepare( const AutomationScratchFolder& folder )
    {
        expected<void> valid = ValidationContext::validateToExpected( folder, {} );
        if ( valid.has_value() == false )
            return valid;
        const AssetPaths& assetPaths = engine::getSubsystem<AssetPaths>();
        // 붙인 도메인(원본 `raw/…` 은 `Content_Raw/`)도 같은 길로 푼다. 사본은 읽기만 하니 디스크 경로 글을 다시 올린다.
        const optional<DiskPath> sourceDisk = assetPaths.toDiskPath( folder._sourceID );
        const AbsolutePath       sourceDir  = sourceDisk.has_value() ? FileUtil::toDiskPath( sourceDisk->str() ) : AbsolutePath{};
        const AbsolutePath       scratchDir = AutomationScratchWorkspaceInternal::makeScratchPath( folder );
        if ( FileUtil::isFolder( sourceDir ) == false )
            return unexpected( Error{ ErrorKind::NotFound, "<Scratch from> is not a content folder (Content/ or the raw domain Content_Raw/)", folder._sourceID } );
        if ( scratchDir.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "<Scratch as> does not resolve to a disk folder", folder._scratchID } );
        // 지난 실행(중단된 것 포함)이 남긴 사본을 통째로 지운다 — 잔여 파일이 다음 실행의 이름을 바꾸지 않게 한다.
        if ( FileUtil::removeFolder( scratchDir ).has_value() == false || FileUtil::ensureFolderExists( scratchDir ).has_value() == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not reset the scratch folder", scratchDir.str() } );
        vector<AbsolutePath> listSourceFile;
        if ( FileUtil::collectFiles( sourceDir, "", listSourceFile, ScanDepth::Recursive ) == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not list the scratch source folder", sourceDir.str() } );
        AssetIdentityRules identityRules;
        if ( identityRules.load( ProcessRoots::get()._project ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the asset identity rules could not be read", AssetIdentityRules::kConfigFile } );
        unordered_map<AssetGUID, AssetGUID>                        mapGUID;
        vector<AutomationScratchWorkspaceInternal::CopiedIdentity> listIdentity;
        AutomationScratchWorkspaceInternal::collectIdentities( identityRules, sourceDir, listSourceFile, folder, mapGUID, listIdentity );
        for ( const AbsolutePath& sourceFile : listSourceFile )
        {
            string relative;
            if ( FileUtil::makeRelativePath( sourceDir, sourceFile, relative ) == false )
                return unexpected( Error{ ErrorKind::ExternalFailure, "could not place a source file under the scratch source folder", sourceFile.str() } );
            const AbsolutePath targetFile = scratchDir.join( relative );
            vector<uint8>      bytes;
            if ( FileUtil::readFile( sourceFile, bytes ).has_value() == false )
                return unexpected( Error{ ErrorKind::ExternalFailure, "could not read a scratch source file", sourceFile.str() } );
            // NUL 이 든 파일은 바이너리다 — 그대로 복사한다. 글 파일은 원본 id 를 사본 id 로, 원본 GUID 를 사본 GUID 로 바꾼다(경로로도 GUID 로도 사본끼리 이어진다).
            const bool bBinary = std::find( bytes.begin(), bytes.end(), uint8{ 0 } ) != bytes.end();
            if ( bBinary )
            {
                if ( FileUtil::writeFile( targetFile, bytes.data(), bytes.size() ).has_value() == false )
                    return unexpected( Error{ ErrorKind::ExternalFailure, "could not write a scratch file", targetFile.str() } );
                continue;
            }
            const string_view sourceText( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
            // 픽스처가 시나리오의 별칭(`as=` — `scratch/tilesetedit/…`)으로 서로를 가리키면 그 id 는 사본 id 그대로라 바꿀 것이 없다(tilesetedit · uiaudit).
            const string text = rebaseIdentities( AutomationScratch::rebaseText( sourceText, folder._sourceID, folder._scratchID ), mapGUID );
            if ( FileUtil::writeFile( targetFile, text ).has_value() == false )
                return unexpected( Error{ ErrorKind::ExternalFailure, "could not write a scratch file", targetFile.str() } );
        }
        for ( const AutomationScratchWorkspaceInternal::CopiedIdentity& identity : listIdentity )
        {
            AssetIndex::record( identity._guid, identity._assetID ); // 사본끼리의 GUID 참조가 파일 감시를 기다리지 않고 풀린다
        }
        if ( AutomationScratchSubsystem* const pCounter = engine::findSubsystem<AutomationScratchSubsystem>() )
            (void)pCounter->_prepareCount.fetch_add( 1 );
        return {};
    }

    string AutomationScratchWorkspace::rebaseIdentities( string_view text, const unordered_map<AssetGUID, AssetGUID>& mapGUID )
    {
        const auto isWordCharacter = []( utf8 character )
        { return ( 'a' <= character && character <= 'z' ) || ( 'A' <= character && character <= 'Z' ) || ( '0' <= character && character <= '9' ); };
        string result;
        result.reserve( text.size() );
        size_t cursor = 0;
        while ( cursor < text.size() )
        {
            size_t end = cursor;
            while ( end < text.size() && isWordCharacter( text[end] ) )
            {
                ++end;
            }
            const string_view         word = text.substr( cursor, end - cursor );
            const optional<AssetGUID> guid = AssetGUID::tryParse( word );
            const auto                copy = guid.has_value() ? mapGUID.find( *guid ) : mapGUID.end();
            if ( copy != mapGUID.end() )
                result.append( copy->second.toString() );
            else
                result.append( word );
            if ( end < text.size() )
                result.push_back( text[end] );
            cursor = end + 1;
        }
        return result;
    }

    FileWritePolicy::RuleSubscription AutomationScratchWorkspace::acquireWriteFilter()
    {
        return FileWritePolicy::registerWriteFilter( &AutomationScratchWorkspaceInternal::allowWrite );
    }

    uint64 AutomationScratchWorkspace::getPrepareCount()
    {
        const AutomationScratchSubsystem* const pCounter = engine::findSubsystem<AutomationScratchSubsystem>();
        return pCounter != nullptr ? pCounter->_prepareCount.load() : 0u; // 엔진 범위가 없으면 만든 사본도 없다
    }
} // namespace sw
