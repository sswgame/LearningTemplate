#include "pch.h"

#include "Editor/Common/Commands/Asset/EditorFolderListing.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"

#include "Editor/Common/Asset/EditorContentScan.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"

#include "Engine/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Base/EngineConstants.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"

namespace sw::editor
{
    namespace
    {
        struct EditorFolderListingInternal
        {
            /** @brief 폴더 읽기 횟수의 상태입니다. 에디터 범위의 상태 저장소가 소유해 에디터마다(테스트마다) 따로 센다. */
            struct ScanStats
            {
                atomic<uint64> _scanCount{ 0 }; ///< `collectChildFolders` 가 디스크를 읽은 횟수. `getChildFolderScanCount` 가 반환한다
            };

            static void appendFolderListingEntry( vector<EditorFolderListingEntry>& outList, const AbsolutePath& path, bool bIsFolder, const AssetPaths& assetPaths )
            {
                EditorFolderListingEntry item;
                item._absolutePath = path;
                item._name         = PathText::getFileNamePart( item._absolutePath.str() );
                item._bIsFolder    = bIsFolder;
                if ( item._bIsFolder == false )
                {
                    item._extension = PathText::getExtension( item._name );
                    item._bReadOnly = FileUtil::isReadOnlyFile( item._absolutePath );
                }

                // 에셋 id(소문자) — 콘텐츠 루트 아래와 작업 도메인(실행 뿌리 아래 `scratch/`)을 한 규칙으로 푼다(`AssetPaths::toAssetID`, 대소문자는 OS 규칙).
                item._relativePath = assetPaths.toAssetID( item._absolutePath );
                if ( item._relativePath.empty() )
                    item._relativePath = PathText::normalizePath( item._name ).str();

                outList.push_back( std::move( item ) );
            }

            /**
             * @brief 폴더 @p folderAbs 의 파생 뿌리 짝 폴더(원본 `raw/x` 와 팩 포함 원본 `x` 는 `imported/x`)에서 산출물 후보를 @p outList 끝에 더합니다. 더했으면 true 입니다.
             * @details 직속만 볼 때는 짝 폴더의 직속 파일, 그리고 직속 폴더 가운데 이 목록의 원본에서 나온 폴더(`a.glb` 의 `a/`)의 하위 파일만 본다. 하위 폴더 원본의 산출물까지 훑으면
             *          원본 뿌리 맨 위를 열 때 파생 뿌리 전체를 읽는다. 파생 뿌리를 직접 연 목록(`content.open imported/…`)은 산출물을 그대로 보이므로 여기서 아무것도 하지 않는다.
             */
            static bool appendOutputCandidates( const AssetPaths& assetPaths, const AbsolutePath& folderAbs, const ScanDepth fileDepth, vector<EditorFolderListingEntry>& outList,
                                                const StopToken& stopToken )
            {
                const string          folderID = assetPaths.toAssetID( folderAbs );
                const ContentRootKind rootKind = AssetPaths::findRootKind( folderID );
                if ( folderID.empty() || rootKind == ContentRootKind::Derived )
                    return false;
                const string mirrorID = AssetIdentityRules::makeImportedID( rootKind == ContentRootKind::Source ? AssetIdentityRules::findImportSourceContentID( folderID ) : folderID );
                if ( mirrorID.empty() )
                    return false; // 원본 뿌리 자신(`raw`)은 짝 폴더가 파생 뿌리 전체다
                const AbsolutePath mirrorAbs = AssetPaths::joinContentPath( assetPaths.getRootFolderPath(), mirrorID );
                if ( FileUtil::isFolder( mirrorAbs ) == false )
                    return false;

                vector<AbsolutePath> listOutput;
                (void)EditorContentScan::collectFiles( mirrorAbs, {}, listOutput, fileDepth, stopToken ); // 표시용 — 멈춘 목록은 collect 가 알린다
                if ( fileDepth == ScanDepth::TopOnly )
                {
                    unordered_set<string> uniqueOwnID;
                    for ( const EditorFolderListingEntry& entry : outList )
                    {
                        if ( entry._bIsFolder == false )
                            uniqueOwnID.insert( PathText::normalizePath( entry._relativePath ).str() );
                    }
                    const AssetIdentityRules&   rules = AssetIdentityRules::getProjectRules();
                    vector<AbsolutePath>        listOutputFolder;
                    vector<AssetImportedSource> listSource;
                    (void)EditorContentScan::collectFolders( mirrorAbs, listOutputFolder, ScanDepth::TopOnly );
                    for ( const AbsolutePath& outputFolder : listOutputFolder )
                    {
                        listSource.clear();
                        rules.collectImportedSources( assetPaths.toAssetID( outputFolder ), listSource );
                        const bool bOwned = std::any_of( listSource.begin(), listSource.end(), [&uniqueOwnID]( const AssetImportedSource& source )
                        { return ContainerUtil::contains( uniqueOwnID, PathText::normalizePath( source._sourceID ).str() ); } );
                        if ( bOwned )
                            (void)EditorContentScan::collectFiles( outputFolder, {}, listOutput, ScanDepth::Recursive, stopToken );
                    }
                }
                for ( const AbsolutePath& output : listOutput )
                {
                    if ( stopToken.isStopRequested() )
                        break;
                    appendFolderListingEntry( outList, output, false, assetPaths );
                }
                return listOutput.empty() == false;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    void EditorFolderListing::collectFolderListing( const AssetPaths& assetPaths, const AbsolutePath& folderAbs, vector<EditorFolderListingEntry>& outList, const ScanDepth fileDepth,
                                                    const StopToken& stopToken )
    {
        outList.clear();
        if ( folderAbs.empty() || FileUtil::isFolder( folderAbs ) == false )
            return;

        // 워커(`EditorFolderListingJob`)에서 돈다 — 경로 상태는 부른 쪽이 넘긴 @p assetPaths 다(읽기만 한다).
        vector<AbsolutePath> listFolder;
        vector<AbsolutePath> listFile;
        // 표시용 목록이다(폴더는 위에서 확인했다) — 도중에 멈춘 목록은 collect 가 경로와 함께 알리고, 모은 데까지 보인다.
        (void)EditorContentScan::collectFolders( folderAbs, listFolder, ScanDepth::TopOnly );
        (void)EditorContentScan::collectFiles( folderAbs, {}, listFile, fileDepth, stopToken );

        for ( const AbsolutePath& folder : listFolder )
        {
            EditorFolderListingInternal::appendFolderListingEntry( outList, folder, true, assetPaths );
        }
        for ( const AbsolutePath& file : listFile )
        {
            if ( stopToken.isStopRequested() )
                return;
            EditorFolderListingInternal::appendFolderListingEntry( outList, file, false, assetPaths );
        }
        const bool bOutputsAppended = EditorFolderListingInternal::appendOutputCandidates( assetPaths, folderAbs, fileDepth, outList, stopToken );
        // 곁 파일(텍스처 형식 변형 · 파생 데이터, `SW_ASSET_COMPANION`)은 원본 에셋의 일부라 따로 보이지 않는다. 보이면 썸네일 · 열기가 이 플랫폼이 못 읽는
        // 형식(ASTC · ETC2 를 데스크톱 D3D12)을 텍스처로 만들다 실패했다(언리얼 콘텐츠 브라우저도 플랫폼 파생 데이터를 에셋으로 보이지 않는다).
        vector<string> listCompanion;
        for ( const EditorFolderListingEntry& entry : outList )
        {
            if ( entry._bIsFolder == false )
                AssetCompanionRule::appendCompanionPaths( entry._relativePath, listCompanion );
        }
        unordered_set<string> uniqueCompanion; // 파일마다 곁 파일 목록을 훑지 않는다(폴더 파일 수 × 곁 파일 후보 수)
        for ( const string& companion : listCompanion )
        {
            uniqueCompanion.insert( PathText::normalizePath( companion ).str() );
        }
        (void)VectorUtil::removeIf( outList, [&uniqueCompanion]( const EditorFolderListingEntry& entry )
        { return entry._bIsFolder == false && ContainerUtil::contains( uniqueCompanion, PathText::normalizePath( entry._relativePath ).str() ); } );
        if ( bOutputsAppended )
            attachImportedOutputs( AssetIdentityRules::getProjectRules(), outList );
    }

    void EditorFolderListing::attachImportedOutputs( const AssetIdentityRules& rules, vector<EditorFolderListingEntry>& inoutList )
    {
        unordered_map<string, size_t> mapOwnerIndex; // 원본 에셋 id(정규화) → 항목 번호
        for ( size_t index = 0; index < inoutList.size(); ++index )
        {
            const EditorFolderListingEntry& entry = inoutList[index];
            if ( entry._bIsFolder == false && AssetPaths::findRootKind( entry._relativePath ) != ContentRootKind::Derived )
                mapOwnerIndex.emplace( PathText::normalizePath( entry._relativePath ).str(), index );
        }
        vector<AssetImportedSource> listSource;
        for ( EditorFolderListingEntry& entry : inoutList )
        {
            if ( AssetPaths::findRootKind( entry._relativePath ) != ContentRootKind::Derived )
                continue;
            listSource.clear();
            rules.collectImportedSources( entry._relativePath, listSource );
            for ( const AssetImportedSource& source : listSource )
            {
                const auto itOwner = mapOwnerIndex.find( PathText::normalizePath( source._sourceID ).str() );
                if ( itOwner == mapOwnerIndex.end() )
                    continue;
                entry._ownerSourceID = inoutList[itOwner->second]._relativePath;
                ++inoutList[itOwner->second]._subAssetCount;
                break;
            }
        }
        // 원본이 이 목록에 없는 산출물(원본이 지워진 찌꺼기)은 보이지 않는다 — 원본을 다시 임포트하면 파생 뿌리가 새로 찬다
        (void)VectorUtil::removeIf( inoutList, []( const EditorFolderListingEntry& entry )
        { return entry._ownerSourceID.empty() && AssetPaths::findRootKind( entry._relativePath ) == ContentRootKind::Derived; } );
    }

    void EditorFolderListing::collectChildFolders( const AbsolutePath& folderAbs, vector<AbsolutePath>& outList )
    {
        outList.clear();
        ++getEditorState<EditorFolderListingInternal::ScanStats>()._scanCount;
        if ( folderAbs.empty() || FileUtil::isFolder( folderAbs ) == false )
            return;

        // 표시용 목록 — 도중에 멈춘 것은 collectFolders 가 알리고 모은 데까지 보인다.
        (void)EditorContentScan::collectFolders( folderAbs, outList, ScanDepth::TopOnly );
    }

    uint64 EditorFolderListing::getChildFolderScanCount()
    {
        return getEditorState<EditorFolderListingInternal::ScanStats>()._scanCount.load();
    }
} // namespace sw::editor
