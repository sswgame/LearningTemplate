#include "pch.h"

#include "Dev/Tools/Client/Automation/Scenario/AutomationScratchWorkspace.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationGoldenUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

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

            /**
             * @brief 원본 파일들의 GUID 마다 사본의 GUID 를 정해 @p outMapGUID(원본 → 사본) · @p outListIdentity(사본 → 사본 id)에 담습니다.
             * @details 사본 GUID 는 원본 GUID 와 사본 폴더 id 에서 난다(`AssetGUID::fromName`). 원본 `.meta` 의 산출물 표 줄도 같은 규칙으로 바꾼다 — 사본 `.meta` 의 글을 이 표로
             *          다시 쓰므로(`rebaseIdentities`) 사본 산출물을 디스크에서 읽을 때(`readIdentity`)와 같은 GUID 이고, 산출물이 사본 폴더에 없어도 원본 산출물과 GUID 가 겹치지 않는다.
             */
            static void collectIdentities( const AssetIdentityRules& rules, const AbsolutePath& sourceDir, const vector<AbsolutePath>& listSourceFile, const AutomationScratchFolder& folder,
                                           unordered_map<AssetGUID, AssetGUID>& outMapGUID, vector<AssetIndexEntry>& outListIdentity )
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
                    string     metaText;
                    AssetMeta  meta;
                    const bool bSourceMetaRead = rules.classify( sourceID ) == AssetIdentityKind::Source && FileUtil::readTextFile( AssetMeta::makePath( sourceFile ), metaText ).has_value() &&
                                                 meta.parseXML( metaText, AssetMeta::makePath( sourceID ) ).has_value();
                    if ( bSourceMetaRead )
                    {
                        for ( const AssetImportOutput& output : meta._listOutput )
                        {
                            const optional<AssetGUID> outputGUID = AssetGUID::tryParse( output._guid );
                            if ( outputGUID.has_value() )
                                outMapGUID.insert_or_assign( *outputGUID, AssetGUID::fromName( *outputGUID, folder._scratchID ) );
                        }
                    }
                    outListIdentity.push_back( AssetIndexEntry{ copy, PathText::joinPath( folder._scratchID, PathText::normalizeSeparators( relative ) ) } );
                }
            }

            /**
             * @brief `FileWritePolicy::WriteFilterSignature` — 문을 세울 때 한 번 푼 지킬 폴더(`AutomationWriteGuard`)로 판정합니다.
             * @details 지킬 폴더는 엔진 범위 서비스(`AutomationScratchSubsystem`)가 든다. 그 주인이 없는 하니스는 부를 때마다 푼다 — 판정은 같은 `evaluate` 다.
             */
            static expected<void> allowWrite( const FileWriteTarget& target )
            {
                const AutomationScratchSubsystem* const pOwner = engine::findSubsystem<AutomationScratchSubsystem>();
                shared_ptr<const AutomationWriteGuard>  pGuard;
                if ( pOwner != nullptr )
                    pGuard = pOwner->getWriteGuard();
                if ( pGuard == nullptr )
                    return AutomationWriteGuard::resolve( ProcessRoots::get()._project, ProcessRoots::get()._content ).evaluate( target );
                return pGuard->evaluate( target );
            }
        };
    } // namespace

    AutomationWriteGuard AutomationWriteGuard::resolve( const AbsolutePath& projectRoot, const AbsolutePath& contentRoot )
    {
        using Internal = AutomationScratchWorkspaceInternal;
        AutomationWriteGuard guard;
        // 지킬 원본(`Content`)이 없는 구성(패키지 - 팩만)에는 막을 것이 없다.
        guard._bHasContentRoot = FileUtil::isFolder( contentRoot );
        if ( guard._bHasContentRoot == false )
            return guard;
        for ( const string_view folder : Internal::kTrackedFolders )
        {
            guard._listTrackedFolder.push_back( ResolvedFolder::resolve( projectRoot.join( folder ) ) );
        }
        for ( const string_view allowed : Internal::kAllowedConfigWrites )
        {
            guard._listAllowedFolder.push_back( ResolvedFolder::resolve( projectRoot.join( allowed ) ) );
        }
        const AbsolutePath fixtureRoot = projectRoot.join( kAutomationFixtureFolder );
        guard._fixtureRoot             = ResolvedFolder::resolve( fixtureRoot );
        guard._goldenFolder            = ResolvedFolder::resolve( fixtureRoot.join( kAutomationGoldenFolder ) );
        // 추적하는 뿌리는 콘텐츠 루트(임포트 산출물도 커밋한다)와 그 이웃 뿌리(`Content_Raw/` · `Content_Dev/`)다.
        vector<AbsolutePath> listRoot{ contentRoot };
        AssetPaths::collectSiblingRoots( contentRoot, listRoot );
        for ( const AbsolutePath& root : listRoot )
        {
            guard._listContentRoot.push_back( ResolvedFolder::resolve( root ) );
        }
        return guard;
    }

    expected<void> AutomationWriteGuard::evaluate( const FileWriteTarget& target ) const
    {
        using Internal = AutomationScratchWorkspaceInternal;
        if ( _bHasContentRoot == false )
            return {};
        const string_view path = target.getPath().str();
        // `..` 는 풀지 않은 글로 사본 폴더를 벗어난다(`scratch/../engine/…`) — 포함 판정은 글 연산이라 받지 않는다.
        if ( PathText::hasParentComponent( path ) )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the path has a '..' segment - a scenario writes to a resolved path", path } );
        // 포함 판정은 OS 대소문자 규칙이다(`isPathUnderRoot`). 사본(작업 도메인)은 실행 뿌리 아래라 콘텐츠 루트 밖이다 — 아래 "루트 밖은 연다" 가 연다.
        // 글만 보면 사본 · 산출물 폴더 안 링크(아직 없는 파일의 조상 포함)가 원본을 가리켜도 연다. 대상과 지킬 뿌리를 링크를 푼 자리로도 본다.

        // 프로젝트 루트의 추적 폴더 — 허용 목록에 든 하위 폴더만 연다(글과 실제 자리가 모두 그 안이어야 한다). 목록은 `kTrackedFolders` 와 같은 차례다.
        for ( size_t index = 0; index < _listTrackedFolder.size(); ++index )
        {
            if ( target.canReach( _listTrackedFolder[index], RootInclusion::IncludeRoot ) == false )
                continue;
            const bool bAllowed = std::any_of( _listAllowedFolder.begin(), _listAllowedFolder.end(), [&target]( const ResolvedFolder& allowed )
            { return target.isUnder( allowed, RootInclusion::IncludeRoot ); } );
            if ( bAllowed )
                return {};
            return unexpected( Error{ ErrorKind::Unsupported, "an automation run may not write this tracked folder (only Config/Editor is open); run on a <Scratch> copy or write under Automation/",
                                      Internal::kTrackedFolders[index] } );
        }

        // 시나리오 픽스처(`Test/Integration/Scenario/Fixtures` — 골든 · 테스트 입력)도 추적 중이다. 골든 기록 실행(`-scenario-update-golden` ·
        // `-scenario-record-missing-golden`)만 그 아래 `golden/` 에 쓴다 — 그 실행이 하는 일이 바로 그것이고, 쓴 파일은 보고에 남아 리뷰한다.
        // 무엇을 덮을지는 판정(`AutomationGoldenUtil::decide`)이 가른다. 글과 푼 자리가 모두 골든 폴더 안이어야 한다(그 안 링크로 다른 자리에 쓰지 않게).
        if ( target.canReach( _fixtureRoot, RootInclusion::IncludeRoot ) )
        {
            // 두 깃발을 함께 줬으면 기록 실행이 아니다 — 그 까닭은 이미지 단언이 알린다(`AutomationGoldenUtil::readWriteMode`).
            const expected<test::BaselineWriteMode> writeMode     = AutomationGoldenUtil::readWriteMode();
            const bool                              bWritesGolden = writeMode.has_value() && *writeMode != test::BaselineWriteMode::Off;
            if ( bWritesGolden && target.isUnder( _goldenFolder, RootInclusion::ExcludeRoot ) )
                return {};
            return unexpected( Error{ ErrorKind::Unsupported, "자동화 실행은 골든을 기록할 때(-scenario-update-golden · -scenario-record-missing-golden)만 시나리오 픽스처의 golden/ 아래에 쓴다",
                                      kAutomationFixtureFolder } );
        }

        const bool bReachesTracked = std::any_of( _listContentRoot.begin(), _listContentRoot.end(), [&target]( const ResolvedFolder& root )
        { return target.canReach( root, RootInclusion::ExcludeRoot ); } );
        if ( bReachesTracked == false )
            return {};
        return unexpected( Error{ ErrorKind::Unsupported, "an automation run may write under Resource only inside this folder (declare <Scratch>); this path is a tracked original", AssetPaths::getDomainName( AssetDomainRole::Scratch ) } );
    }

    void AutomationScratchSubsystem::setWriteGuard( shared_ptr<const AutomationWriteGuard> pGuard )
    {
        // 앞 것은 잠금 밖에서 놓는다(잎 잠금 안에서 해제하지 않는다).
        {
            ScopedLock<mutex> lock{ _writeGuardMutex };
            std::swap( _pWriteGuard, pGuard );
        }
    }

    shared_ptr<const AutomationWriteGuard> AutomationScratchSubsystem::getWriteGuard() const
    {
        ScopedLock<mutex> lock{ _writeGuardMutex };
        return _pWriteGuard;
    }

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
        unordered_map<AssetGUID, AssetGUID> mapGUID;
        vector<AssetIndexEntry>             listIdentity;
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
            const bool bBinary = VectorUtil::contains( bytes, uint8{ 0 } );
            if ( bBinary )
            {
                if ( FileUtil::writeFile( targetFile, bytes ).has_value() == false )
                    return unexpected( Error{ ErrorKind::ExternalFailure, "could not write a scratch file", targetFile.str() } );
                continue;
            }
            const string_view sourceText( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
            // 픽스처가 시나리오의 별칭(`as=` — `scratch/tilesetedit/…`)으로 서로를 가리키면 그 id 는 사본 id 그대로라 바꿀 것이 없다(tileset_edit · ui_audit).
            const string text = rebaseIdentities( AutomationScratch::rebaseText( sourceText, folder._sourceID, folder._scratchID ), mapGUID );
            if ( FileUtil::writeFile( targetFile, text ).has_value() == false )
                return unexpected( Error{ ErrorKind::ExternalFailure, "could not write a scratch file", targetFile.str() } );
        }
        for ( const AssetIndexEntry& identity : listIdentity )
        {
            AssetIndex::record( identity._guid, identity._assetID ); // 사본끼리의 GUID 참조가 파일 감시를 기다리지 않고 풀린다
        }
        if ( AutomationScratchSubsystem* const pCounter = engine::findSubsystem<AutomationScratchSubsystem>() )
            (void)pCounter->_prepareCount.fetch_add( 1 );
        return {};
    }

    string AutomationScratchWorkspace::rebaseIdentities( string_view text, const unordered_map<AssetGUID, AssetGUID>& mapGUID )
    {
        string result;
        result.reserve( text.size() );
        size_t cursor = 0;
        while ( cursor < text.size() )
        {
            size_t end = cursor;
            while ( end < text.size() && CharUtil::isAlphaNumeric( text[end] ) )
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

    FileWritePolicy::WriteFilterSubscription AutomationScratchWorkspace::acquireWriteFilter()
    {
        // 지킬 폴더의 실제 자리는 문을 세울 때 한 번 푼다 — 쓰기마다 폴더 여섯을 열어 읽지 않는다. 게이트를 걸기 전에 둔다(건 순간부터 다른 스레드의 쓰기가 묻는다).
        if ( AutomationScratchSubsystem* const pOwner = engine::findSubsystem<AutomationScratchSubsystem>() )
            pOwner->setWriteGuard( make_shared<const AutomationWriteGuard>( AutomationWriteGuard::resolve( ProcessRoots::get()._project, ProcessRoots::get()._content ) ) );
        return FileWritePolicy::registerWriteFilter( &AutomationScratchWorkspaceInternal::allowWrite );
    }

    uint64 AutomationScratchWorkspace::getPrepareCount()
    {
        const AutomationScratchSubsystem* const pCounter = engine::findSubsystem<AutomationScratchSubsystem>();
        return pCounter != nullptr ? pCounter->_prepareCount.load() : 0u; // 엔진 범위가 없으면 만든 사본도 없다
    }
} // namespace sw
